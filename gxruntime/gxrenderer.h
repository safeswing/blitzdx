#ifndef GXRENDERER_H
#define GXRENDERER_H

// Renderer-neutral lifecycle contract for BlitzDX.
// This header must not include DirectDraw, Direct3D 7, or Direct3D 12 headers.
// The initial target is Windows; platform-specific window handles are supplied
// through the create-info structure without exposing a graphics API's objects.
#include <windows.h>

// DirectX 12 is the preferred renderer. The original DX7 backend remains
// available as a compatibility path for older projects and unsupported modes.
enum gxRendererType{
    GX_RENDERER_DIRECTX7 = 0,
    GX_RENDERER_DIRECTX12 = 1
};

enum gxRendererWindowMode{
    GX_RENDERER_WINDOWED = 0,
    GX_RENDERER_FULLSCREEN = 1,
    GX_RENDERER_BORDERLESS = 2
};

struct gxRendererCreateInfo{
    HWND window;
    HINSTANCE instance;
    int width;
    int height;
    int colorBits;
    gxRendererWindowMode windowMode;
    bool enable3D;
    bool verticalSync;
    bool drawTestPattern;

    gxRendererCreateInfo():
        window(0), instance(0), width(0), height(0), colorBits(0),
        windowMode(GX_RENDERER_WINDOWED), enable3D(false), verticalSync(true),
        drawTestPattern(false){
    }
};

struct gxRendererCapabilities{
    bool hardwareAcceleration;
    bool windowed;
    bool fullscreen;
    bool depthBuffer;
    bool renderToTexture;
    unsigned int maxTextureSize;
    unsigned int maxTextureStages;

    gxRendererCapabilities():
        hardwareAcceleration(false), windowed(false), fullscreen(false),
        depthBuffer(false), renderToTexture(false), maxTextureSize(0),
        maxTextureStages(0){
    }
};

// Low-level device/presentation lifecycle shared by renderer implementations.
// API-specific resources and command translation stay inside each backend.
// The current DX7 implementation is not migrated to this interface in Stage 2;
// the interface remains the shared lifecycle contract for the DX12 backend
// and future renderer-neutral engine work.
class gxRendererBackend{
public:
    virtual ~gxRendererBackend(){}

    virtual gxRendererType getType() const = 0;
    virtual const char *getName() const = 0;

    virtual bool initialize(const gxRendererCreateInfo &createInfo) = 0;
    virtual void shutdown() = 0;

    virtual bool resize(int width, int height) = 0;
    virtual bool beginFrame() = 0;
    virtual bool endFrame() = 0;
    virtual bool present(bool waitForVSync) = 0;

    virtual void suspend() = 0;
    virtual bool resume() = 0;
    virtual bool isDeviceLost() const = 0;

    virtual gxRendererCapabilities getCapabilities() const = 0;
    virtual const char *getLastError() const = 0;
};

#endif // GXRENDERER_H
