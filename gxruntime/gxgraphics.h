
#ifndef GXGRAPHICS_H
#define GXGRAPHICS_H

// Legacy DirectX 7 graphics/2D compatibility implementation. The DX12
// backend currently owns native 3D scene rendering through gxScene.

#include <ft2build.h>
#include FT_FREETYPE_H

#include <set>
#include <string>
#include "gxlegacy_dx7.h"

#include "ddutil.h"

#include "gxfont.h"
#include "gxcanvas.h"
#include "gxscene.h"
#include "gxmesh.h"
#include "gxmovie.h"

class gxRuntime;
class gxCanvas;
struct gxDX12Vertex2D;

class gxGraphics{
public:
	IDirectDraw7 *dirDraw;
	IDirectDraw *ds_dirDraw;

	IDirect3D7 *dir3d;
	IDirect3DDevice7 *dir3dDev;
	D3DDEVICEDESC7 dir3dDevDesc;
	DDPIXELFORMAT primFmt,zbuffFmt;

	DDPIXELFORMAT texRGBFmt[2],texAlphaFmt[2],texRGBAlphaFmt[2],texRGBMaskFmt[2];

	FT_Library ftLibrary;

	gxGraphics( gxRuntime *runtime,IDirectDraw7 *dirDraw,IDirectDrawSurface7 *front,IDirectDrawSurface7 *back,bool d3d );
	~gxGraphics();

	void backup();
	bool restore();

	gxRuntime *runtime;

private:

	gxCanvas *front_canvas,*back_canvas;
	bool gfx_lost;
	gxMesh *dummy_mesh;
	bool ft_initialized;
	gxFont *default_font;
    gxCanvas *dx12RenderTargetCanvas;
    gxCanvas *dx12PostFXDirtTexture;
    gxCanvas *dx12PostFXSSRProbeTexture;

	DDSURFACEDESC2 initDesc( int w,int h,int flags );
	ddSurf *createSurface( int width,int height,int flags );
	ddSurf *loadSurface( const std::string &f,int flags );

	std::set<gxFont*> font_set;
	std::set<gxCanvas*> canvas_set;
	std::set<gxMesh*> mesh_set;
	std::set<gxScene*> scene_set;
	std::set<gxMovie*> movie_set;
	std::set<std::string> font_res;

	DDGAMMARAMP _gammaRamp;
	IDirectDrawGammaControl *_gamma;

	/***** GX INTERFACE *****/
public:
	enum {
		GRAPHICS_WINDOWED = 1,	//windowed mode
		GRAPHICS_SCALED = 2,		//scaled window
		GRAPHICS_3D = 4,			//3d mode! Hurrah!
		GRAPHICS_AUTOSUSPEND = 8,	//suspend graphics when app suspended
		GRAPHICS_BORDERLESS = 16
	};

	//MANIPULATORS
	void vwait();
	void flip( bool vwait );

	//SPECIAL!
	void copy( gxCanvas *dest,int dx,int dy,int dw,int dh,gxCanvas *src,int sx,int sy,int sw,int sh );

	//NEW! Gamma control!
	void setGamma( int r,int g,int b,float dr,float dg,float db );
	void getGamma( int r,int g,int b,float *dr,float *dg,float *db );
	void updateGamma( bool calibrate );

	//ACCESSORS
	int getWidth()const;
	int getHeight()const;
	int getDepth()const;
	int getScanLine()const;
	int getAvailVidmem()const;
	int getTotalVidmem()const;

	gxCanvas *getFrontCanvas()const;
	gxCanvas *getBackCanvas()const;
	gxFont *getDefaultFont()const;
	bool readDX12Pixels( const gxCanvas *canvas,unsigned char *rgba,int destinationPitch )const;
	bool writeDX12Pixels( const gxCanvas *canvas,const unsigned char *rgba,int sourcePitch );

    // Selects a native DX12 offscreen camera target. Passing null or either
    // display canvas selects the swapchain backbuffer. The selection is
    // applied at BeginScene and can be changed during an open frame.
    void setDX12RenderTarget(gxCanvas *canvas);
    gxCanvas *getDX12RenderTarget()const;
    bool activateDX12RenderTarget();
    bool isDX12GPUCanvas(const gxCanvas *canvas)const;
    bool isDX12RenderTargetCanvas(const gxCanvas *canvas)const;
    enum DX12PostFXParameter {
        POSTFX_HDR_CONTRAST=1, POSTFX_HDR_PIVOT, POSTFX_HDR_WHITE_POINT,
        POSTFX_HDR_SHOULDER, POSTFX_HDR_TOE, POSTFX_HDR_SATURATION,
        POSTFX_HDR_VIBRANCE, POSTFX_HDR_WHITE_BALANCE, POSTFX_HDR_TINT,
        POSTFX_BLOOM_SOFT_KNEE, POSTFX_BLOOM_RADIUS, POSTFX_BLOOM_TINT,
        POSTFX_BLOOM_CLAMP, POSTFX_BLOOM_DIRT, POSTFX_BLOOM_ANAMORPHIC,
        POSTFX_VIGNETTE_RADIUS, POSTFX_VIGNETTE_FEATHER,
        POSTFX_VIGNETTE_ROUNDNESS, POSTFX_VIGNETTE_CENTER,
        POSTFX_VIGNETTE_COLOR, POSTFX_VIGNETTE_DESATURATION,
        POSTFX_CA_START_RADIUS, POSTFX_CA_FALLOFF, POSTFX_CA_DIRECTION,
        POSTFX_CA_QUALITY, POSTFX_CA_CHANNEL_WEIGHTS,
        POSTFX_FXAA_ENABLED, POSTFX_FXAA_SUBPIXEL, POSTFX_FXAA_THRESHOLDS,
        POSTFX_DOF_ENABLED=30, POSTFX_DOF_FOCUS, POSTFX_DOF_AUTOFOCUS,
        POSTFX_DOF_BLUR, POSTFX_DOF_NEAR_FAR_SCALE, POSTFX_DOF_HIGHLIGHT,
        POSTFX_DOF_BLADE_COUNT, POSTFX_DOF_ANAMORPHIC,
        POSTFX_MOTION_BLUR_ENABLED, POSTFX_MOTION_BLUR_SHUTTER,
        POSTFX_MOTION_BLUR_SAMPLES, POSTFX_MOTION_BLUR_MAX_VELOCITY,
        POSTFX_MOTION_BLUR_CAMERA_SCALE, POSTFX_MOTION_BLUR_OBJECT_SCALE,
        POSTFX_MOTION_BLUR_CENTER_MASK, POSTFX_INCLUDE_2D,
        POSTFX_SSR_ENABLED=46, POSTFX_SSR_MAX_DISTANCE, POSTFX_SSR_ROUGHNESS_CUTOFF,
        POSTFX_SSR_STEPS, POSTFX_SSR_THICKNESS, POSTFX_SSR_EDGE_FADE, POSTFX_SSR_BLUR,
        POSTFX_GOD_RAYS_ENABLED=53, POSTFX_GOD_RAYS_INTENSITY, POSTFX_GOD_RAYS_EXPOSURE,
        POSTFX_GOD_RAYS_DENSITY, POSTFX_GOD_RAYS_DECAY, POSTFX_GOD_RAYS_WEIGHT,
        POSTFX_GOD_RAYS_QUALITY, POSTFX_GOD_RAYS_RESOLUTION, POSTFX_GOD_RAYS_SOURCE,
        POSTFX_HDR_ACES=62, POSTFX_DIRECTIONAL_SHADOWS, POSTFX_SHADOW_DISTANCE,
        POSTFX_SHADOW_CASCADE_LAMBDA, POSTFX_SHADOW_PCF, POSTFX_SHADOW_RESOLUTION,
        POSTFX_SSR_RAY_BIAS, POSTFX_VIGNETTE_CURVE
    };
    enum DX12GodRaysQuality {
        GOD_RAYS_QUALITY_VERY_LOW=0, GOD_RAYS_QUALITY_LOW, GOD_RAYS_QUALITY_MEDIUM,
        GOD_RAYS_QUALITY_HIGH, GOD_RAYS_QUALITY_VERY_HIGH, GOD_RAYS_QUALITY_ULTRA,
        GOD_RAYS_QUALITY_HIGH_ULTRA
    };
    void setDX12PostFXHDR(float intensity);
    void setDX12PostFXBloom(float intensity,float threshold);
    void setDX12PostFXVignette(float intensity);
    void setDX12PostFXChromaticAberration(float intensityPixels);
    void setDX12PostFXParameter(int parameter,float a,float b,float c,float d);
    void setDX12PostFXGodRaysQuality(const char *quality);
    void setDX12PostFXGodRaysResolution(const char *percentage);
    void setDX12PostFXDirtTexture(gxCanvas *texture);
    void setDX12PostFXSSRProbeTexture(gxCanvas *texture);

	// 2D commands are submitted directly only when this canvas is the current
    // swapchain canvas or the currently-bound DX12 offscreen render target.
	bool isDX12DisplayCanvas( const gxCanvas *canvas )const;
	bool drawDX12( const gxCanvas *target,const gxDX12Vertex2D *vertices,int vertexCount,
		gxCanvas *texture,unsigned int maskColor,bool useColorKey,bool alphaBlend,
		bool modulateTextureWithVertexColor=false );

	//OBJECTS
	gxCanvas *createCanvas( int width,int height,int flags );
	gxCanvas *loadCanvas( const std::string &file,int flags );
	gxCanvas *verifyCanvas( gxCanvas *canvas );
	void freeCanvas( gxCanvas *canvas );

	gxMovie *openMovie( const std::string &file,int flags );
	gxMovie *verifyMovie( gxMovie *movie );
	void closeMovie( gxMovie *movie );

	gxFont *loadFont(const std::string &font,int height);
	gxFont *verifyFont( gxFont *font );
	void freeFont( gxFont *font );

	gxScene *createScene( int flags );
	gxScene *verifyScene( gxScene *scene );
	void freeScene( gxScene *scene );

	gxMesh *createMesh( int max_verts,int max_tris,int flags );
	gxMesh *verifyMesh( gxMesh *mesh );
	void freeMesh( gxMesh *mesh );
};

#endif
