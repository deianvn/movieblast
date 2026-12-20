#pragma once

#include <SDL3/SDL.h>

namespace movieblast::platform {

class Kit2dSdlBridge {
public:
    static SDL_Window* activeWindow() noexcept;
    static SDL_Renderer* activeRenderer() noexcept;
    static bool isInitialized() noexcept;
};

} // namespace movieblast::platform
