# Install the compiler runtime DLLs (libstdc++, libgcc, winpthread) next to the executables.
# Their location depends on the distribution:
#  - Debian/Ubuntu: compiler library directories, reported by -print-file-name
#  - Arch/Fedora: bin directory of the target environment (CMAKE_FIND_ROOT_PATH)
#  - MSYS2 (native build): same directory as the compiler
function(install_mingw_runtime destination)
    get_filename_component(compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(search_dirs "")
    foreach(root IN LISTS CMAKE_FIND_ROOT_PATH)
        list(APPEND search_dirs "${root}/bin" "${root}/sys-root/mingw/bin")
    endforeach()
    list(APPEND search_dirs "${compiler_dir}")

    # The libgcc variant depends on the exception model of the toolchain, only one of them exists
    foreach(name libstdc++-6 libwinpthread-1 libgcc_s_seh-1 libgcc_s_dw2-1 libgcc_s_sjlj-1)
        execute_process(
            COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=${name}.dll
            OUTPUT_VARIABLE compiler_path
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        set(candidates "")
        # When the file is not found, the compiler prints back the bare file name
        if (IS_ABSOLUTE "${compiler_path}")
            list(APPEND candidates "${compiler_path}")
        endif()
        foreach(dir IN LISTS search_dirs)
            list(APPEND candidates "${dir}/${name}.dll")
        endforeach()

        set(found FALSE)
        foreach(candidate IN LISTS candidates)
            if (EXISTS "${candidate}")
                get_filename_component(candidate "${candidate}" REALPATH)
                install(FILES "${candidate}" DESTINATION "${destination}" RENAME ${name}.dll)
                set(found TRUE)
                break()
            endif()
        endforeach()
        if (NOT found AND name STREQUAL "libstdc++-6")
            message(WARNING "${name}.dll not found, it will not be installed")
        endif()
    endforeach()
endfunction()
