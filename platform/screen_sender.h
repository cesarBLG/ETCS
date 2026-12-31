/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <mutex>
#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXWebSocket.h>
#include "platform.h"

/*
 * Sends the rendered image to an external program using HTTP, for example to show it in the cab of Open Rails.
 * Each image is the body of a POST request:
 *  - 4 bytes: width, little-endian
 *  - 4 bytes: height, little-endian
 *  - width * height * 4 bytes: pixels in R, G, B, A order, by rows from the top left corner
 * The mouse clicks on that screen are received with a WebSocket. Each message contains the position in pixels of the image:
 *  {"type":"touch","action":"press","x":120.5,"y":30.0}
 * Network is used from the threads of the library, so that the UI is not affected if the program is slow or is not running.
 */
class ScreenSender : private PlatformUtil::NoCopy
{
private:
	const std::string image_url;
	const Uint64 capture_interval;

	// Only used by the UI thread
	std::string frame, last_frame;
	Uint64 last_capture = 0, last_frame_time = 0;
	bool capture_failed = false;

	// Shared, protected by mutex
	std::mutex mutex;
	bool sending = false, accepted = true;
	std::vector<UiPlatform::InputEvent> input_events;

	// Only used by the thread of http
	std::string last_message;

	// Only used by the thread of events
	bool input_pressed = false;

	// Last members, so that their threads finish before destroying the rest
	ix::HttpClient http;
	ix::WebSocket events;

	void on_response(const ix::HttpResponse &response);
	void on_event(const ix::WebSocketMessage &message);
	void process_event(const std::string &text);
	void push_input(UiPlatform::InputEvent ev);

public:
	ScreenSender(const std::string &url, int max_fps);
	// Must be called when the image is complete, just before presenting it
	void capture(SDL_Renderer *renderer, const SDL_Rect &area, bool upside_down);
	// Returns the input events received since the last call. Coordinates are pixels of the captured area
	std::vector<UiPlatform::InputEvent> take_input();
};
