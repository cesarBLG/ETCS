/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "screen_sender.h"
#include <algorithm>
#include <nlohmann/json.hpp>

static const int HEADER_SIZE = 8;
static const int NETWORK_TIMEOUT_S = 2;
static const int PING_INTERVAL_S = 2;
static const int RETRY_INTERVAL_MS = 1000;
// Open Rails removes the image if it is not received for 5 seconds, so it is repeated even if there are no changes
static const int REPEAT_INTERVAL_MS = 1000;

// http://localhost:2150/externalscreen?name=etcs -> http://localhost:2150/externalscreen/image?name=etcs
static std::string get_image_url(std::string url) {
	url.insert(std::min(url.find('?'), url.size()), "/image");
	return url;
}

// http://localhost:2150/externalscreen?name=etcs -> ws://localhost:2150/externalscreen?name=etcs
static std::string get_events_url(std::string url) {
	if (url.compare(0, 4, "http") == 0)
		url.replace(0, 4, "ws");
	return url;
}

ScreenSender::ScreenSender(const std::string &url, int max_fps) : image_url(get_image_url(url)), capture_interval(1000 / std::clamp(max_fps, 1, 60)), http(true) {
	events.setUrl(get_events_url(url));
	events.disablePerMessageDeflate();
	events.setHandshakeTimeout(NETWORK_TIMEOUT_S);
	// The connection is closed if a ping is not answered before the next one
	events.setPingInterval(PING_INTERVAL_S);
	events.setMinWaitBetweenReconnectionRetries(RETRY_INTERVAL_MS);
	events.setMaxWaitBetweenReconnectionRetries(RETRY_INTERVAL_MS);
	events.setOnMessageCallback([this](const ix::WebSocketMessagePtr &message) { on_event(*message); });
	events.start();
}

void ScreenSender::capture(SDL_Renderer *renderer, const SDL_Rect &area, bool upside_down) {
	Uint64 now = SDL_GetTicks();
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (sending || now < last_capture + (accepted ? capture_interval : RETRY_INTERVAL_MS))
			return;
	}
	last_capture = now;

	SDL_Surface *surf = SDL_RenderReadPixels(renderer, &area);
	if (surf == nullptr) {
		if (!capture_failed)
			SDL_Log("Screen sender: SDL_RenderReadPixels failed: %s", SDL_GetError());
		capture_failed = true;
		return;
	}
	capture_failed = false;

	const int w = surf->w, h = surf->h;
	frame.resize(HEADER_SIZE + (size_t)w * h * 4);
	for (int i = 0; i < 4; i++) {
		frame[i] = (char)(w >> (8 * i));
		frame[4 + i] = (char)(h >> (8 * i));
	}
	char *pixels = &frame[HEADER_SIZE];
	bool converted = SDL_ConvertPixels(w, h, surf->format, surf->pixels, surf->pitch, SDL_PIXELFORMAT_RGBA32, pixels, w * 4);
	SDL_DestroySurface(surf);
	if (!converted)
		return;
	// Alpha of the window is not relevant, the screen is always opaque
	for (size_t i = HEADER_SIZE + 3; i < frame.size(); i += 4)
		frame[i] = (char)255;
	if (upside_down) {
		Uint32 *first = reinterpret_cast<Uint32*>(pixels);
		std::reverse(first, first + (size_t)w * h);
	}

	if (frame == last_frame && now - last_frame_time < REPEAT_INTERVAL_MS)
		return;
	last_frame.swap(frame);
	last_frame_time = now;

	ix::HttpRequestArgsPtr request = http.createRequest(image_url, ix::HttpClient::kPost);
	request->extraHeaders["Content-Type"] = "application/octet-stream";
	request->body = last_frame;
	request->connectTimeout = NETWORK_TIMEOUT_S;
	request->transferTimeout = NETWORK_TIMEOUT_S;
	{
		std::lock_guard<std::mutex> lock(mutex);
		sending = true;
	}
	http.performRequest(request, [this](const ix::HttpResponsePtr &response) { on_response(*response); });
}

std::vector<UiPlatform::InputEvent> ScreenSender::take_input() {
	std::vector<UiPlatform::InputEvent> events;
	std::lock_guard<std::mutex> lock(mutex);
	events.swap(input_events);
	return events;
}

void ScreenSender::on_response(const ix::HttpResponse &response) {
	const bool ok = response.statusCode == 204;
	std::string message;
	if (ok)
		message = "sending images to " + image_url;
	else if (response.errorCode == ix::HttpErrorCode::CannotConnect)
		message = "waiting for " + image_url;
	else if (response.errorCode != ix::HttpErrorCode::Ok)
		message = "images not sent: " + response.errorMsg;
	else
		message = "images rejected by " + image_url + " with status " + std::to_string(response.statusCode);
	// Log only the changes of state, instead of a message for each image
	if (message != last_message)
		SDL_Log("Screen sender: %s", message.c_str());
	last_message = message;

	std::lock_guard<std::mutex> lock(mutex);
	sending = false;
	accepted = ok;
}

void ScreenSender::on_event(const ix::WebSocketMessage &message) {
	switch (message.type) {
		case ix::WebSocketMessageType::Open:
			SDL_Log("Screen sender: receiving clicks");
			break;
		case ix::WebSocketMessageType::Message:
			process_event(message.str);
			break;
		case ix::WebSocketMessageType::Close:
			SDL_Log("Screen sender: clicks not available: %s", message.closeInfo.reason.c_str());
			// Do not leave a button pressed if the connection is lost. Position is outside the screen to avoid activating it.
			if (input_pressed)
				push_input({ UiPlatform::InputEvent::Action::Release, -100, -100 });
			break;
		default:
			break;
	}
}

void ScreenSender::process_event(const std::string &text) {
	auto j = nlohmann::json::parse(text, nullptr, false);
	// There may be other types of messages in the future
	if (!j.is_object() || !j.contains("type") || j["type"] != "touch" || !j.contains("action") || !j["action"].is_string()
		|| !j.contains("x") || !j["x"].is_number() || !j.contains("y") || !j["y"].is_number())
		return;

	UiPlatform::InputEvent ev;
	const std::string action = j["action"];
	if (action == "press")
		ev.action = UiPlatform::InputEvent::Action::Press;
	else if (action == "move")
		ev.action = UiPlatform::InputEvent::Action::Move;
	else if (action == "release")
		ev.action = UiPlatform::InputEvent::Action::Release;
	else
		return;
	ev.x = j["x"];
	ev.y = j["y"];
	push_input(ev);
}

void ScreenSender::push_input(UiPlatform::InputEvent ev) {
	input_pressed = ev.action != UiPlatform::InputEvent::Action::Release;
	std::lock_guard<std::mutex> lock(mutex);
	input_events.push_back(ev);
}
