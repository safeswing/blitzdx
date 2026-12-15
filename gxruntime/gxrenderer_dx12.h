#ifndef GXRENDERER_DX12_H
#define GXRENDERER_DX12_H

#include "gxrenderer.h"
#include <string>
#include <string.h>

// DirectX 12 implementation of the renderer lifecycle contract.
// DirectX 12 types are intentionally hidden behind a private implementation
// so the shared BlitzDX headers remain independent of D3D12 and DXGI.
struct gxRendererDX12Impl;
class gxMesh;
class gxCanvas;

enum{
    GX_DX12_RENDER_FEATURE_FLIPPED_TRIS=0x00010000,
    GX_DX12_RENDER_FEATURE_PBR=0x00020000
};

// Pixel-space 2D vertex submitted by gxCanvas. color is ARGB8, UVs are
// normalized to the source canvas, and x/y are in display-canvas pixels.
struct gxDX12Vertex2D{
    float x,y,u,v;
    unsigned int color;
};

// One native DX12 texture layer copied from a Blitz3D surface render state.
// Matrix uses Blitz3D's four-row, three-column texture transform layout.
struct gxDX12TextureStage{
    gxCanvas *canvas;
    int flags;
    int blend;
    int cubeMode;
    int direct12Map,direct12Channel;
    float direct12Intensity;
    bool hasMatrix;
    float matrix[4][3];
    gxDX12TextureStage():canvas(0),flags(0),blend(0),cubeMode(0),direct12Map(0),direct12Channel(0),direct12Intensity(1.0f),hasMatrix(false){
        memset(matrix,0,sizeof(matrix));
        matrix[0][0]=1.0f; matrix[1][1]=1.0f; matrix[3][2]=1.0f;
    }
};

// Renderer-neutral lighting payload copied from the active Blitz3D scene.
// Directions and positions are kept in world space here and transformed into
// view space per draw, so multiple cameras can share the same scene lights.
struct gxDX12Light{
    int type; // 0=directional, 1=point, 2=spot
    float position[3];
    float direction[3];
    float diffuse[3];
    float specular[3];
    float range;
    float attenuation0,attenuation1,attenuation2;
    float innerConeCos,outerConeCos,falloff;
};

class gxRendererDX12 : public gxRendererBackend{
public:
    gxRendererDX12();
    virtual ~gxRendererDX12();

    virtual gxRendererType getType() const;
    virtual const char *getName() const;

    virtual bool initialize(const gxRendererCreateInfo &createInfo);
    virtual void shutdown();

    virtual bool resize(int width, int height);
    // Recreate the device, swapchain and renderer-owned resources after a
    // DXGI device-removed/reset/hung condition. The last create-info is kept
    // by the renderer so gxScene can recover without replacing its backend
    // pointer.
    bool recover();
    virtual bool beginFrame();
    virtual bool endFrame();
    virtual bool present(bool waitForVSync);

    void setViewport(int x,int y,int width,int height);
    void setLighting(const float ambient[3],const gxDX12Light *lights,int lightCount);
    void setMaterial(const float color[3],float alpha,float shininess,float roughness=1.0f,float metallic=0.0f);
    void setFog(int mode,const float color[3],float start,float end,float density);
    // Independent DX12-only post-processing controls. Each setter updates only
    // its own effect; chromatic aberration is measured in screen pixels.
    void setPostFXHDR(float intensity);
    void setPostFXBloom(float intensity,float threshold);
    void setPostFXVignette(float intensity);
    void setPostFXChromaticAberration(float intensityPixels);
    void setPostFXParameter(int parameter,float a,float b,float c,float d);
    void setPostFXGodRaysQuality(const char *quality);
    void setPostFXGodRaysResolution(const char *percentage);
    void setPostFXDirtTexture(gxCanvas *texture);
    void setPostFXSSRProbeTexture(gxCanvas *texture);
    void setTexture(gxCanvas *canvas,int texStateFlags,int textureBlend);
    void setTextureStages(const gxDX12TextureStage *stages,int stageCount);
    void setRenderFeatures(int featureFlags);
    // Surface blend mode, alpha-test cutoff and the scene's depth mode are
    // translated into native D3D12 pipeline-state selection for each draw.
    void setRenderMode(int blendMode,bool alphaTest,float alphaReference);
    void setDepthMode(int depthMode);
    void clear(float red,float green,float blue,float alpha,bool clearColor,bool clearDepth);
    bool drawMesh(const gxMesh &mesh,int firstVertex,int vertexCount,int firstTriangle,int triangleCount,
                  const float *world,const float *view,const float *projection);
    // Flushes the current camera's queued geometry. Called by gxScene::end
    // after all casters are known, before the 2D overlay is submitted.
    bool flushScene();
    // Submit a triangle list in pixel coordinates to the current DX12
    // framebuffer (swapchain or selected offscreen target). A null texture draws vertex colors; color-keyed blits discard
    // the source mask color in the pixel shader. The clip rectangle is a
    // display-space scissor and is intersected with the swapchain bounds.
    bool draw2D(const gxDX12Vertex2D *vertices,int vertexCount,gxCanvas *texture,
                int logicalWidth,int logicalHeight,
                int clipLeft,int clipTop,int clipRight,int clipBottom,
                unsigned int maskColor,bool useColorKey,bool alphaBlend,
                bool modulateTextureWithVertexColor=false);

    // Native offscreen render targets. A gxCanvas is promoted lazily to a
    // DX12 color/depth target; it can later be sampled as a normal 2D texture.
    // selectRenderTarget(nullptr) restores the swapchain backbuffer.
    bool selectRenderTarget(gxCanvas *canvas);
    bool beginRenderTarget(gxCanvas *canvas);
    bool endRenderTarget();
    bool hasRenderTarget(const gxCanvas *canvas) const;
    bool isActiveRenderTarget(const gxCanvas *canvas) const;
    void releaseRenderTarget(gxCanvas *canvas);
    // Retire cached mesh uploads after the frame-slot fences that may still
    // reference them have completed. Safe to call while a frame is recording.
    void releaseMesh(const gxMesh *mesh);
    bool readbackRenderTarget(gxCanvas *canvas,unsigned char *rgba,int destinationPitch);
    bool uploadRenderTarget(gxCanvas *canvas,const unsigned char *rgba,int sourcePitch);

    // Synchronous CPU access to the active swapchain backbuffer. These calls
    // flush and fence the current frame, copy through a readback/upload buffer,
    // then reopen the same frame so later Blitz3D draws can continue.
    bool readbackDisplay(unsigned char *rgba,int destinationPitch);
    bool uploadDisplay(const unsigned char *rgba,int sourcePitch);

    virtual void suspend();
    virtual bool resume();
    virtual bool isDeviceLost() const;

    virtual gxRendererCapabilities getCapabilities() const;
    virtual const char *getLastError() const;
    // Returns and clears the most recently completed GPU profiler report.
    std::string takeProfilerReport();

private:
    gxRendererDX12Impl *impl;
    bool drawMeshImmediate(const gxMesh &mesh,int firstVertex,int vertexCount,int firstTriangle,int triangleCount,
                           const float *world,const float *view,const float *projection);

    gxRendererDX12(const gxRendererDX12 &);
    gxRendererDX12 &operator=(const gxRendererDX12 &);
};

#endif // GXRENDERER_DX12_H
