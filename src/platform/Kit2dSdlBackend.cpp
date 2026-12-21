#include "platform/Kit2dSdlBackend.hpp"

#include <kit2d/core/Err.hpp>
#include <kit2d/core/Flags.hpp>
#include <kit2d/core/Log.hpp>
#include <kit2d/platform/Backend.hpp>

#include <SDL3/SDL.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace movieblast::platform {
namespace {

SDL_Window* gActiveWindow = nullptr;
SDL_Renderer* gActiveRenderer = nullptr;
bool gInitialized = false;

void checkSdl(bool ok) {
    if (!ok) {
        throw kit2d::Err { SDL_GetError() };
    }
}

SDL_FRect toSdlFRect(const kit2d::Rect& rect) {
    return {
        static_cast<float>(rect.x),
        static_cast<float>(rect.y),
        static_cast<float>(rect.width),
        static_cast<float>(rect.height),
    };
}

using UniqueSdlTexture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;

class SdlBridgeTexture final : public kit2d::platform::TextureResource {
public:
    SdlBridgeTexture(
        kit2d::Point size,
        UniqueSdlTexture tex,
        const std::shared_ptr<SDL_Renderer>& renderer
    )
        : TextureResource(size), texture(std::move(tex)), renderer(renderer) {}

    ~SdlBridgeTexture() override {
        if (renderer.expired()) {
            texture.release();
        }
    }

    UniqueSdlTexture texture;
    std::weak_ptr<SDL_Renderer> renderer;
};

class SdlBridgeRenderDevice final : public kit2d::platform::RenderDevice {
public:
    explicit SdlBridgeRenderDevice(SDL_Renderer* rawRenderer) {
        if (!rawRenderer) {
            throw kit2d::Err { SDL_GetError() };
        }
        renderer_.reset(rawRenderer, SDL_DestroyRenderer);
        gActiveRenderer = rawRenderer;
    }

    ~SdlBridgeRenderDevice() override {
        if (gActiveRenderer == renderer_.get()) {
            gActiveRenderer = nullptr;
        }
    }

    std::unique_ptr<kit2d::platform::TextureResource> loadTexture(const char* path) override {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface {
            SDL_LoadBMP(path),
            SDL_DestroySurface
        };
        if (!surface) {
            throw kit2d::Err { SDL_GetError() };
        }
        UniqueSdlTexture texture {
            SDL_CreateTextureFromSurface(renderer_.get(), surface.get()),
            SDL_DestroyTexture
        };
        if (!texture) {
            throw kit2d::Err { SDL_GetError() };
        }
        checkSdl(SDL_SetTextureScaleMode(texture.get(), SDL_SCALEMODE_NEAREST));
        return std::make_unique<SdlBridgeTexture>(
            kit2d::Point { surface->w, surface->h },
            std::move(texture),
            renderer_
        );
    }

#if defined(KIT2D_HAS_RGBA_UPLOAD)
    std::unique_ptr<kit2d::platform::TextureResource> createRgbaTexture(
        kit2d::Point size, const std::uint8_t* pixels, std::size_t pitch) override {
        UniqueSdlTexture texture { SDL_CreateTexture(renderer_.get(), SDL_PIXELFORMAT_RGBA32,
            SDL_TEXTUREACCESS_STATIC, size.x, size.y), SDL_DestroyTexture };
        if (!texture) throw kit2d::Err { SDL_GetError() };
        checkSdl(SDL_UpdateTexture(texture.get(), nullptr, pixels, static_cast<int>(pitch)));
        checkSdl(SDL_SetTextureScaleMode(texture.get(), SDL_SCALEMODE_LINEAR));
        checkSdl(SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_BLEND));
        return std::make_unique<SdlBridgeTexture>(size, std::move(texture), renderer_);
    }
#endif

    std::unique_ptr<kit2d::platform::TextureResource> createSolidTexture(
        kit2d::Point size,
        kit2d::Color color
    ) override {
        UniqueSdlTexture texture {
            SDL_CreateTexture(
                renderer_.get(),
                SDL_PIXELFORMAT_RGBA8888,
                SDL_TEXTUREACCESS_TARGET,
                size.x,
                size.y
            ),
            SDL_DestroyTexture
        };
        if (!texture) {
            throw kit2d::Err { SDL_GetError() };
        }
        checkSdl(SDL_SetTextureScaleMode(texture.get(), SDL_SCALEMODE_NEAREST));
        checkSdl(SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_BLEND));
        auto* prevTarget = SDL_GetRenderTarget(renderer_.get());
        kit2d::Color prevColor {};
        SDL_GetRenderDrawColor(renderer_.get(), &prevColor.r, &prevColor.g, &prevColor.b, &prevColor.a);
        checkSdl(SDL_SetRenderTarget(renderer_.get(), texture.get()));
        setColor(color);
        clear();
        checkSdl(SDL_SetRenderTarget(renderer_.get(), prevTarget));
        setColor(prevColor);
        return std::make_unique<SdlBridgeTexture>(size, std::move(texture), renderer_);
    }

    void setTarget(const kit2d::platform::TextureResource* texture) override {
        checkSdl(SDL_SetRenderTarget(renderer_.get(), texture ? nativeTexture(*texture) : nullptr));
    }

    void setClipRect(const kit2d::Rect* rect) override {
        if (!rect) {
            checkSdl(SDL_SetRenderClipRect(renderer_.get(), nullptr));
            return;
        }
        const SDL_Rect clip { rect->x, rect->y, rect->width, rect->height };
        checkSdl(SDL_SetRenderClipRect(renderer_.get(), &clip));
    }

    void setColor(kit2d::Color color) override {
        checkSdl(SDL_SetRenderDrawColor(renderer_.get(), color.r, color.g, color.b, color.a));
    }

    kit2d::Point getOutputSize() const override {
        kit2d::Point size {};
        checkSdl(SDL_GetCurrentRenderOutputSize(renderer_.get(), &size.x, &size.y));
        return size;
    }

    void clear() override {
        checkSdl(SDL_RenderClear(renderer_.get()));
    }

    void drawTexture(
        const kit2d::platform::TextureResource& texture,
        const kit2d::Rect& source,
        const kit2d::Rect& destination
    ) override {
        const SDL_FRect src = toSdlFRect(source);
        const SDL_FRect dst = toSdlFRect(destination);
        checkSdl(SDL_RenderTexture(renderer_.get(), nativeTexture(texture), &src, &dst));
    }

    void drawGeometry(
        const kit2d::platform::TextureResource& texture,
        const kit2d::Vertex* vertices,
        int vertexCount,
        const int* indices,
        int indexCount,
        kit2d::BlendMode blendMode
    ) override {
        if (!vertices || vertexCount < 0 || indexCount < 0 || (!indices && indexCount > 0)) {
            throw kit2d::Err { "Invalid geometry buffer" };
        }
        auto* nativeTex = nativeTexture(texture);
        scratchVertices_.resize(static_cast<std::size_t>(vertexCount));
        for (int i = 0; i < vertexCount; ++i) {
            const auto& v = vertices[i];
            scratchVertices_[static_cast<std::size_t>(i)] = {
                { v.x, v.y },
                { v.color.r / 255.0f, v.color.g / 255.0f, v.color.b / 255.0f, v.color.a / 255.0f },
                { v.u, v.v }
            };
        }

        SDL_BlendMode prevMode = SDL_BLENDMODE_BLEND;
        SDL_GetTextureBlendMode(nativeTex, &prevMode);
        SDL_SetTextureBlendMode(
            nativeTex,
            blendMode == kit2d::BlendMode::Alpha ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE
        );
        const bool ok = SDL_RenderGeometry(
            renderer_.get(),
            nativeTex,
            scratchVertices_.data(),
            vertexCount,
            indices,
            indexCount
        );
        SDL_SetTextureBlendMode(nativeTex, prevMode);
        checkSdl(ok);
    }

    void drawPoint(int x, int y) override {
        checkSdl(SDL_RenderPoint(renderer_.get(), static_cast<float>(x), static_cast<float>(y)));
    }

    void drawLine(int x1, int y1, int x2, int y2) override {
        checkSdl(SDL_RenderLine(
            renderer_.get(),
            static_cast<float>(x1),
            static_cast<float>(y1),
            static_cast<float>(x2),
            static_cast<float>(y2)
        ));
    }

    void drawRect(const kit2d::Rect& rect) override {
        const SDL_FRect native = toSdlFRect(rect);
        checkSdl(SDL_RenderRect(renderer_.get(), &native));
    }

    void fillRect(const kit2d::Rect& rect) override {
        const SDL_FRect native = toSdlFRect(rect);
        checkSdl(SDL_RenderFillRect(renderer_.get(), &native));
    }

    void present() override {
        checkSdl(SDL_RenderPresent(renderer_.get()));
    }

private:
    SDL_Texture* nativeTexture(const kit2d::platform::TextureResource& texture) const {
        const auto* sdlTex = dynamic_cast<const SdlBridgeTexture*>(&texture);
        if (!sdlTex || sdlTex->renderer.lock().get() != renderer_.get()) {
            throw kit2d::Err { "Texture belongs to a different graphics device" };
        }
        return sdlTex->texture.get();
    }

    std::shared_ptr<SDL_Renderer> renderer_;
    std::vector<SDL_Vertex> scratchVertices_;
};

class SdlBridgeDisplay final : public kit2d::platform::Display {
public:
    SdlBridgeDisplay(const char* title, const kit2d::Rect& bounds, std::uint32_t flags) {
        SDL_WindowFlags sdlFlags = 0;
        if (flags & kit2d::Flags::WINDOW_FULLSCREEN || flags & kit2d::Flags::WINDOW_FULLSCREEN_DESKTOP) {
            sdlFlags |= SDL_WINDOW_FULLSCREEN;
        }
        if (flags & kit2d::Flags::WINDOW_RESIZABLE) {
            sdlFlags |= SDL_WINDOW_RESIZABLE;
        }
        if (flags & kit2d::Flags::WINDOW_HIDDEN) {
            sdlFlags |= SDL_WINDOW_HIDDEN;
        }
        if (flags & kit2d::Flags::WINDOW_ALLOW_HIGHDPI) {
            sdlFlags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
        }

        window_.reset(SDL_CreateWindow(title, bounds.width, bounds.height, sdlFlags));
        if (!window_) {
            throw kit2d::Err { SDL_GetError() };
        }
        gActiveWindow = window_.get();

        SDL_Renderer* rawRenderer = SDL_CreateRenderer(window_.get(), nullptr);
        if (!rawRenderer) {
            gActiveWindow = nullptr;
            throw kit2d::Err { SDL_GetError() };
        }
        SDL_SetRenderDrawBlendMode(rawRenderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderVSync(rawRenderer, 1);
        renderer_ = std::make_unique<SdlBridgeRenderDevice>(rawRenderer);
    }

    ~SdlBridgeDisplay() override {
        renderer_.reset();
        if (gActiveWindow == window_.get()) {
            gActiveWindow = nullptr;
        }
    }

    kit2d::Rect getBounds() const override {
        kit2d::Rect rect {};
        SDL_GetWindowPosition(window_.get(), &rect.x, &rect.y);
        SDL_GetWindowSize(window_.get(), &rect.width, &rect.height);
        return rect;
    }

    kit2d::platform::RenderDevice& getRenderer() override {
        return *renderer_;
    }

    bool pollInput(kit2d::platform::InputWriter&) override {
        return true;
    }

private:
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_ { nullptr, SDL_DestroyWindow };
    std::unique_ptr<SdlBridgeRenderDevice> renderer_;
};

} // namespace

SDL_Window* Kit2dSdlBridge::activeWindow() noexcept { return gActiveWindow; }
SDL_Renderer* Kit2dSdlBridge::activeRenderer() noexcept { return gActiveRenderer; }
bool Kit2dSdlBridge::isInitialized() noexcept { return gInitialized; }

} // namespace movieblast::platform

namespace kit2d {

void logWarning(const char* message) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", message ? message : "");
}

void logError(const char* message) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", message ? message : "");
}

} // namespace kit2d

namespace kit2d::platform {

void initialize(std::uint32_t flags) {
    SDL_InitFlags sdlFlags = 0;
    if (flags & Flags::INIT_VIDEO) sdlFlags |= SDL_INIT_VIDEO;
    if (flags & Flags::INIT_AUDIO) sdlFlags |= SDL_INIT_AUDIO;
    if (flags & Flags::INIT_JOYSTICK) sdlFlags |= SDL_INIT_JOYSTICK;
    if (flags & Flags::INIT_GAMECONTROLLER) sdlFlags |= SDL_INIT_GAMEPAD;
    if (flags & Flags::INIT_EVENTS) sdlFlags |= SDL_INIT_EVENTS;
    if (!SDL_Init(sdlFlags)) {
        throw kit2d::Err { SDL_GetError() };
    }
    movieblast::platform::gInitialized = true;
}

void shutdown() noexcept {
    movieblast::platform::gActiveRenderer = nullptr;
    movieblast::platform::gActiveWindow = nullptr;
    movieblast::platform::gInitialized = false;
    SDL_Quit();
}

void delay(int milliseconds) {
    if (milliseconds > 0) SDL_Delay(static_cast<Uint32>(milliseconds));
}

double timeSeconds() {
    return static_cast<double>(SDL_GetPerformanceCounter()) /
        static_cast<double>(SDL_GetPerformanceFrequency());
}

int countDisplays() {
    int count = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&count);
    SDL_free(ids);
    return count > 0 ? count : 1;
}

Rect getDisplayBounds(int displayIndex) {
    int count = 0;
    std::unique_ptr<SDL_DisplayID, decltype(&SDL_free)> ids {
        SDL_GetDisplays(&count),
        SDL_free
    };
    if (!ids || count <= 0) return { 0, 0, 1280, 720 };
    if (displayIndex < 0 || displayIndex >= count) displayIndex = 0;
    SDL_Rect rect {};
    if (!SDL_GetDisplayBounds(ids.get()[displayIndex], &rect)) return { 0, 0, 1280, 720 };
    return { rect.x, rect.y, rect.w, rect.h };
}

std::unique_ptr<Display> openDisplay(
    const char* title,
    const Rect& bounds,
    std::uint32_t flags,
    InputWriter&
) {
    return std::make_unique<movieblast::platform::SdlBridgeDisplay>(title, bounds, flags);
}

std::shared_ptr<const std::vector<float>> loadSoundSamples(const char*) {
    return std::make_shared<const std::vector<float>>();
}

} // namespace kit2d::platform
