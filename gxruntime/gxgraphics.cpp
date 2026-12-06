
#include "std.h"
#include "gxgraphics.h"
#include "gxruntime.h"
#include "gxrenderer_dx12.h"

extern gxRuntime *gx_runtime;

static string gxFindDefaultFontFile(){
	char windowsPath[MAX_PATH+2]={0};
	UINT length=GetWindowsDirectoryA(windowsPath,MAX_PATH);
	if(length==0 || length>=MAX_PATH) return string();
	const char *fontNames[]={"arial.ttf","segoeui.ttf","tahoma.ttf","verdana.ttf"};
	for(size_t i=0;i<sizeof(fontNames)/sizeof(fontNames[0]);++i){
		string candidate=string(windowsPath)+"\\Fonts\\"+fontNames[i];
		DWORD attributes=GetFileAttributesA(candidate.c_str());
		if(attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY)) return candidate;
	}
	return string();
}

gxGraphics::gxGraphics( gxRuntime *rt,IDirectDraw7 *dd,IDirectDrawSurface7 *fs,IDirectDrawSurface7 *bs,bool d3d ):
runtime(rt),dirDraw(dd),dir3d(0),dir3dDev(0),gfx_lost(false),dummy_mesh(0),ft_initialized(false),default_font(0),dx12RenderTargetCanvas(0),dx12PostFXDirtTexture(0),dx12PostFXSSRProbeTexture(0){
	ftLibrary=0;

	dirDraw->QueryInterface( IID_IDirectDraw,(void**)&ds_dirDraw );

	front_canvas=d_new gxCanvas( this,fs,0 );
	back_canvas=d_new gxCanvas( this,bs,0 );

	front_canvas->cls();
	back_canvas->cls();

	ft_initialized=(FT_Init_FreeType(&ftLibrary)==0 && ftLibrary!=0);
	if(ft_initialized){
		const string defaultFontFile=gxFindDefaultFontFile();
		if(!defaultFontFile.empty()) default_font=loadFont(defaultFontFile,16);
	}
	front_canvas->setFont(default_font);
	back_canvas->setFont(default_font);

	memset(&primFmt,0,sizeof(primFmt));
	primFmt.dwSize=sizeof(primFmt);
	fs->GetPixelFormat( &primFmt );

	//are we fullscreen?
	_gamma=0;
	if( fs!=bs ){
		if( fs->QueryInterface( IID_IDirectDrawGammaControl,(void**)&_gamma )>=0 ){
			if( _gamma->GetGammaRamp( 0,&_gammaRamp )<0 ) _gamma=0;
		}
	}
	if( !_gamma ){
		for( int k=0;k<256;++k ) _gammaRamp.red[k]=_gammaRamp.blue[k]=_gammaRamp.green[k]=k;
	}
}

gxGraphics::~gxGraphics(){
	if( _gamma ) _gamma->Release();
#ifdef PRO
	while( scene_set.size() ) freeScene( *scene_set.begin() );
#endif
	while( movie_set.size() ) closeMovie( *movie_set.begin() );
	while( font_set.size() ) freeFont( *font_set.begin() );
	while( canvas_set.size() ) freeCanvas( *canvas_set.begin() );

	set<string>::iterator it;
	for( it=font_res.begin();it!=font_res.end();++it ) RemoveFontResource( (*it).c_str() );
	font_res.clear();

	delete back_canvas;
	delete front_canvas;

	if(ft_initialized && ftLibrary){ FT_Done_FreeType(ftLibrary); ftLibrary=0; ft_initialized=false; }

	ds_dirDraw->Release();

	dirDraw->RestoreDisplayMode();
	dirDraw->Release();
}

void gxGraphics::setGamma( int r,int g,int b,float dr,float dg,float db ){
	_gammaRamp.red[r&255]=dr*257.0f;
	_gammaRamp.green[g&255]=dg*257.0f;
	_gammaRamp.blue[b&255]=db*257.0f;
}

void gxGraphics::updateGamma( bool calibrate ){
	if( !_gamma ) return;
	_gamma->SetGammaRamp( calibrate ? DDSGR_CALIBRATE : 0,&_gammaRamp );
}

void gxGraphics::getGamma( int r,int g,int b,float *dr,float *dg,float *db ){
	*dr=_gammaRamp.red[r&255]/257.0f;
	*dg=_gammaRamp.green[g&255]/257.0f;
	*db=_gammaRamp.blue[b&255]/257.0f;
}

void gxGraphics::backup(){
}

bool gxGraphics::restore(){

	while( dirDraw->TestCooperativeLevel()!=DD_OK ){

		if( dirDraw->TestCooperativeLevel()==DDERR_WRONGMODE ) return false;

		Sleep( 100 );
	}

	if( back_canvas->getSurface()->IsLost()==DD_OK ) return true;

	dirDraw->RestoreAllSurfaces();

	//restore all canvases
	set<gxCanvas*>::iterator it;
	for( it=canvas_set.begin();it!=canvas_set.end();++it ){
		(*it)->restore();
	}

#ifdef PRO
	//restore all meshes (b3d surfaces)
	set<gxMesh*>::iterator mesh_it;
	for( mesh_it=mesh_set.begin();mesh_it!=mesh_set.end();++mesh_it ){
		(*mesh_it)->restore();
	}
	if( dir3d ) dir3d->EvictManagedTextures();
#endif

	return true;
}

gxCanvas *gxGraphics::getFrontCanvas()const{
	return front_canvas;
}

gxCanvas *gxGraphics::getBackCanvas()const{
	return back_canvas;
}

gxFont *gxGraphics::getDefaultFont()const{
	return default_font;
}

bool gxGraphics::readDX12Pixels( const gxCanvas *canvas,unsigned char *rgba,int destinationPitch )const{
	if(!runtime || !rgba) return false;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if(!renderer) return false;
	bool result=false;
	if(canvas==front_canvas || canvas==back_canvas) result=renderer->readbackDisplay(rgba,destinationPitch);
	else if(renderer->hasRenderTarget(canvas)) result=renderer->readbackRenderTarget(const_cast<gxCanvas*>(canvas),rgba,destinationPitch);
	if(!result){ runtime->debugLog(renderer->getLastError()); return false; }
	return true;
}

bool gxGraphics::writeDX12Pixels( const gxCanvas *canvas,const unsigned char *rgba,int sourcePitch ){
	if(!runtime || !rgba) return false;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if(!renderer) return false;
	bool result=false;
	if(canvas==front_canvas || canvas==back_canvas) result=renderer->uploadDisplay(rgba,sourcePitch);
	else if(renderer->hasRenderTarget(canvas)) result=renderer->uploadRenderTarget(const_cast<gxCanvas*>(canvas),rgba,sourcePitch);
	if(!result){ runtime->debugLog(renderer->getLastError()); return false; }
	return true;
}

void gxGraphics::setDX12RenderTarget(gxCanvas *canvas){
	if(canvas && !verifyCanvas(canvas)) return;
	if(canvas==front_canvas || canvas==back_canvas) canvas=0;
	dx12RenderTargetCanvas=canvas;
	if(runtime && runtime->getActiveRenderer()==GX_RENDERER_DIRECTX12){
		gxRendererDX12 *renderer=runtime->getDX12Renderer();
		if(renderer && !renderer->selectRenderTarget(canvas))
			runtime->debugLog(renderer->getLastError());
	}
}

gxCanvas *gxGraphics::getDX12RenderTarget()const{
	return dx12RenderTargetCanvas;
}

bool gxGraphics::activateDX12RenderTarget(){
	if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return true;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	return renderer ? renderer->selectRenderTarget(dx12RenderTargetCanvas) : false;
}

bool gxGraphics::isDX12RenderTargetCanvas(const gxCanvas *canvas)const{
	if(!canvas || !runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return false;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	return renderer && renderer->hasRenderTarget(canvas);
}

bool gxGraphics::isDX12GPUCanvas(const gxCanvas *canvas)const{
	return isDX12DisplayCanvas(canvas) || isDX12RenderTargetCanvas(canvas);
}

void gxGraphics::setDX12PostFXHDR(float intensity){
	// PostFX is deliberately DX12-only. Legacy DirectX 7 rendering is untouched.
	if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if(renderer) renderer->setPostFXHDR(intensity);
}

void gxGraphics::setDX12PostFXBloom(float intensity,float threshold){
	if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if(renderer) renderer->setPostFXBloom(intensity,threshold);
}

void gxGraphics::setDX12PostFXVignette(float intensity){
	if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if(renderer) renderer->setPostFXVignette(intensity);
}

void gxGraphics::setDX12PostFXChromaticAberration(float intensityPixels){
	if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if(renderer) renderer->setPostFXChromaticAberration(intensityPixels);
}

void gxGraphics::setDX12PostFXParameter(int parameter,float a,float b,float c,float d){
    if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
    gxRendererDX12 *renderer=runtime->getDX12Renderer();
    if(renderer) renderer->setPostFXParameter(parameter,a,b,c,d);
}

void gxGraphics::setDX12PostFXGodRaysQuality(const char *quality){
    if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
    gxRendererDX12 *renderer=runtime->getDX12Renderer();
    if(renderer) renderer->setPostFXGodRaysQuality(quality);
}

void gxGraphics::setDX12PostFXGodRaysResolution(const char *percentage){
    if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
    gxRendererDX12 *renderer=runtime->getDX12Renderer();
    if(renderer) renderer->setPostFXGodRaysResolution(percentage);
}

void gxGraphics::setDX12PostFXDirtTexture(gxCanvas *texture){
    if(texture && !verifyCanvas(texture)) return;
    dx12PostFXDirtTexture=texture;
    if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
    gxRendererDX12 *renderer=runtime->getDX12Renderer();
    if(renderer) renderer->setPostFXDirtTexture(texture);
}

void gxGraphics::setDX12PostFXSSRProbeTexture(gxCanvas *texture){
    if(texture && (!verifyCanvas(texture) || !(texture->getFlags() & gxCanvas::CANVAS_TEX_CUBE))) return;
    dx12PostFXSSRProbeTexture=texture;
    if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return;
    gxRendererDX12 *renderer=runtime->getDX12Renderer();
    if(renderer) renderer->setPostFXSSRProbeTexture(texture);
}

void gxGraphics::vwait(){
	dirDraw->WaitForVerticalBlank( DDWAITVB_BLOCKBEGIN,0 );
}

void gxGraphics::flip( bool v ){
	runtime->flip( v );
}

void gxGraphics::copy( gxCanvas *dest,int dx,int dy,int dw,int dh,gxCanvas *src,int sx,int sy,int sw,int sh ){
	RECT r={ dx,dy,dx+dw,dy+dh };
	if( isDX12DisplayCanvas(dest) ){
		dest->blitstretch(dx,dy,dw,dh,src,sx,sy,sw,sh,true);
		return;
	}
	ddUtil::copy( dest->getSurface(),dx,dy,dw,dh,src->getSurface(),sx,sy,sw,sh );
	dest->damage( r );
}

int gxGraphics::getScanLine()const{
	DWORD t=0;
	dirDraw->GetScanLine( &t );
	return t;
}

int gxGraphics::getTotalVidmem()const{
	DDCAPS caps={sizeof(caps)};
	dirDraw->GetCaps( &caps,0 );
	return caps.dwVidMemTotal / 1024;
}

int gxGraphics::getAvailVidmem()const{
	DDCAPS caps={sizeof(caps)};
	dirDraw->GetCaps( &caps,0 );
	return caps.dwVidMemFree / 1024;
}

gxMovie *gxGraphics::openMovie( const string &file,int flags ){

	IAMMultiMediaStream *iam_stream;

	if( CoCreateInstance(
		CLSID_AMMultiMediaStream,NULL,CLSCTX_INPROC_SERVER,
        IID_IAMMultiMediaStream,(void **)&iam_stream )==S_OK ){

		if( iam_stream->Initialize( STREAMTYPE_READ,AMMSF_NOGRAPHTHREAD,NULL )==S_OK ){

			if( iam_stream->AddMediaStream( ds_dirDraw,&MSPID_PrimaryVideo,0,NULL )==S_OK ){

				iam_stream->AddMediaStream( NULL,&MSPID_PrimaryAudio,AMMSF_ADDDEFAULTRENDERER,NULL );

				WCHAR *path=new WCHAR[ file.size()+1 ];
				MultiByteToWideChar( CP_ACP,0,file.c_str(),-1,path,sizeof(WCHAR)*(file.size()+1) );
				int n=iam_stream->OpenFile( path,0 );
				delete path;

				if( n==S_OK ){
					gxMovie *movie=d_new gxMovie( this,iam_stream );
					movie_set.insert( movie );
					return movie;
				}
			}
		}
		iam_stream->Release();
	}
	return 0;
}

gxMovie *gxGraphics::verifyMovie( gxMovie *m ){
	return movie_set.count( m ) ? m : 0;
}

void gxGraphics::closeMovie( gxMovie *m ){
	if( movie_set.erase( m ) ) delete m;
}

gxCanvas *gxGraphics::createCanvas( int w,int h,int flags ){
	ddSurf *s=ddUtil::createSurface( w,h,flags,this );
	if( !s ) return 0;
	gxCanvas *c=d_new gxCanvas( this,s,flags );
	c->setFont(default_font);
	canvas_set.insert( c );
	c->cls();
	return c;
}

gxCanvas *gxGraphics::loadCanvas( const string &f,int flags ){
	ddSurf *s=ddUtil::loadSurface( f,flags,this );
	if( !s ) return 0;
	gxCanvas *c=d_new gxCanvas( this,s,flags );
	c->setFont(default_font);
	canvas_set.insert( c );
	return c;
}

gxCanvas *gxGraphics::verifyCanvas( gxCanvas *c ){
	return canvas_set.count( c ) || c==front_canvas || c==back_canvas ? c : 0;
}

void gxGraphics::freeCanvas( gxCanvas *c ){
	if(!c) return;
	if(dx12RenderTargetCanvas==c) setDX12RenderTarget(0);
	if(dx12PostFXDirtTexture==c) setDX12PostFXDirtTexture(0);
	if(dx12PostFXSSRProbeTexture==c) setDX12PostFXSSRProbeTexture(0);
	if(runtime && runtime->getActiveRenderer()==GX_RENDERER_DIRECTX12){
		gxRendererDX12 *renderer=runtime->getDX12Renderer();
		if(renderer) renderer->releaseRenderTarget(c);
	}
	if( canvas_set.erase( c ) ) delete c;
}


bool gxGraphics::isDX12DisplayCanvas( const gxCanvas *canvas )const{
	if(!runtime || runtime->getActiveRenderer()!=GX_RENDERER_DIRECTX12) return false;
	if(canvas==front_canvas || canvas==back_canvas) return true;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if(!renderer) return false;
	if(renderer->isActiveRenderTarget(canvas)) return true;
	// Any canvas that already owns a native target must route drawing through
	// DX12, even when it is passed explicitly as a destination rather than the
	// current SetBuffer. This avoids writing stale DirectDraw mirrors over GPU
	// render-target contents on the next texture upload.
	if(canvas && renderer->hasRenderTarget(canvas)){
		if(renderer->selectRenderTarget(const_cast<gxCanvas*>(canvas)))
			return renderer->isActiveRenderTarget(canvas);
		return false;
	}
	// The selected SetBuffer target is re-bound lazily after Flip/readback has
	// closed the previous command list. This keeps 2D-only render-target frames
	// working even when the program does not issue another RenderWorld first.
	if(canvas && canvas==dx12RenderTargetCanvas){
		if(renderer->selectRenderTarget(const_cast<gxCanvas*>(canvas)))
			return renderer->isActiveRenderTarget(canvas);
	}
	return false;
}

bool gxGraphics::drawDX12( const gxCanvas *target,const gxDX12Vertex2D *vertices,int vertexCount,
	gxCanvas *texture,unsigned int maskColor,bool useColorKey,bool alphaBlend,
	bool modulateTextureWithVertexColor ){
	if( !isDX12DisplayCanvas(target) || !runtime ) return false;
	gxRendererDX12 *renderer=runtime->getDX12Renderer();
	if( !renderer ) return false;
	int clipX,clipY,clipW,clipH;
	target->getViewport(&clipX,&clipY,&clipW,&clipH);
	if( !renderer->draw2D(vertices,vertexCount,texture,target->getWidth(),target->getHeight(),
		clipX,clipY,clipX+clipW,clipY+clipH,maskColor,useColorKey,alphaBlend,modulateTextureWithVertexColor) ){
		runtime->debugLog(renderer->getLastError());
		return false;
	}
	return true;
}

int gxGraphics::getWidth()const{
	return front_canvas->getWidth();
}

int gxGraphics::getHeight()const{
	return front_canvas->getHeight();
}

int gxGraphics::getDepth()const{
	return front_canvas->getDepth();
}

gxFont *gxGraphics::loadFont(const string &f,int height) {
	if(!ft_initialized || !ftLibrary || f.empty() || height<=0) return 0;
	gxFont* newFont = new gxFont(ftLibrary, this, f, height);
	if(!newFont || !newFont->isValid()){ delete newFont; return 0; }
	font_set.emplace(newFont);
	return newFont;
}

gxFont *gxGraphics::verifyFont( gxFont *f ){
	return font_set.count( f ) ? f : 0;
}

void gxGraphics::freeFont( gxFont *f ){
	if(!f || !font_set.count(f)) return;
	gxFont *replacement=(f==default_font) ? 0 : default_font;
	if(f==default_font) default_font=0;
	// A canvas may still have this font selected. Replace those references
	// before destroying its FreeType face to prevent a later Text use-after-free.
	for(set<gxCanvas*>::iterator it=canvas_set.begin();it!=canvas_set.end();++it)
		(*it)->replaceFont(f,replacement);
	if(front_canvas) front_canvas->replaceFont(f,replacement);
	if(back_canvas) back_canvas->replaceFont(f,replacement);
	font_set.erase(f);
	delete f;
}

//////////////
// 3D STUFF //
//////////////

#ifdef PRO

static int maxDevType;

static HRESULT CALLBACK enumDevice( char *desc,char *name,D3DDEVICEDESC7 *devDesc,void *context ){
	gxGraphics *g=(gxGraphics*)context;
	int t=0;
	GUID guid=devDesc->deviceGUID;
	if( guid==IID_IDirect3DRGBDevice ) t=1;
	else if( guid==IID_IDirect3DHALDevice ) t=2;
	else if( guid==IID_IDirect3DTnLHalDevice ) t=3;
	if( t>maxDevType ){
		g->dir3dDevDesc=*devDesc;
		maxDevType=t;
	}
	return D3DENUMRET_OK;
}

static HRESULT CALLBACK enumZbuffFormat( LPDDPIXELFORMAT format,void *context ){
	gxGraphics *g=(gxGraphics*)context;
	if( format->dwZBufferBitDepth==g->primFmt.dwRGBBitCount ){
		g->zbuffFmt=*format;
		return D3DENUMRET_CANCEL;
	}
	if( format->dwZBufferBitDepth>g->zbuffFmt.dwZBufferBitDepth ){
		if( format->dwZBufferBitDepth<g->primFmt.dwRGBBitCount ){
			g->zbuffFmt=*format;
		}
	}
	return D3DENUMRET_OK;
}

struct TexFmt{
	DDPIXELFORMAT fmt;
	int bits,a_bits,rgb_bits;
};

static int cntBits( int mask ){
	int n=0;
	for( int k=0;k<32;++k ){
		if( mask & (1<<k) ) ++n;
	}
	return n;
}

static vector<TexFmt> tex_fmts;

static HRESULT CALLBACK enumTextureFormat( DDPIXELFORMAT *fmt,void *p ){
	TexFmt t;
	t.fmt=*fmt;
	t.bits=fmt->dwRGBBitCount;
	t.a_bits=(fmt->dwFlags & DDPF_ALPHAPIXELS) ? cntBits(fmt->dwRGBAlphaBitMask) : 0;
	t.rgb_bits=(fmt->dwFlags & DDPF_RGB) ? cntBits(fmt->dwRBitMask|fmt->dwGBitMask|fmt->dwBBitMask) : 0;

	tex_fmts.push_back( t );

	return D3DENUMRET_OK;
}

static string itobin( int n ){
	string t;
	for( int k=0;k<32;n<<=1,++k ){
		t+=(n&0x80000000) ? '1' : '0';
	}
	return t;
}

#ifdef BETA
static void debugPF( const DDPIXELFORMAT &pf ){
	string t;
	t="Bits:"+itoa( pf.dwRGBBitCount );
	gx_runtime->debugLog( t.c_str() );
	t="R Mask:"+itobin( pf.dwRBitMask );
	gx_runtime->debugLog( t.c_str() );
	t="G Mask:"+itobin( pf.dwGBitMask );
	gx_runtime->debugLog( t.c_str() );
	t="B Mask:"+itobin( pf.dwBBitMask );
	gx_runtime->debugLog( t.c_str() );
	t="A Mask:"+itobin( pf.dwRGBAlphaBitMask );
	gx_runtime->debugLog( t.c_str() );
}
#endif

static void pickTexFmts( gxGraphics *g,int hi ){
	//texRGBFmt.
	{
		int pick=-1,max=0,bits;
		for( int d=g->primFmt.dwRGBBitCount;d<=32;d+=8 ){
			for( int k=0;k<tex_fmts.size();++k ){
				const TexFmt &t=tex_fmts[k];
				if( t.bits>d || !t.rgb_bits || t.rgb_bits<max ) continue;
				if( t.rgb_bits==max && t.bits>=bits ) continue;
				pick=k;max=t.rgb_bits;bits=t.bits;
			}
			if( !hi && pick>=0 ) break;
		}
		if( pick<0 ) g->texRGBFmt[hi]=g->primFmt;
		else g->texRGBFmt[hi]=tex_fmts[pick].fmt;
	}
	//texAlphaFmt
	{
		int pick=-1,max=0,bits;
		for( int d=g->primFmt.dwRGBBitCount;d<=32;d+=8 ){
			for( int k=0;k<tex_fmts.size();++k ){
				const TexFmt &t=tex_fmts[k];
				if( t.bits>d || !t.a_bits || t.a_bits<max ) continue;
				if( t.a_bits==max && t.bits>=bits ) continue;
				pick=k;max=t.a_bits;bits=t.bits;
			}
			if( !hi && pick>=0 ) break;
		}
		if( pick<0 ) g->texAlphaFmt[hi]=g->primFmt;
		else g->texAlphaFmt[hi]=tex_fmts[pick].fmt;
	}
	//texRGBAlphaFmt
	{
		int pick=-1,a8rgb8=-1,max=0,bits;
		for( int d=g->primFmt.dwRGBBitCount;d<=32;d+=8 ){
			for( int k=0;k<tex_fmts.size();++k ){
				const TexFmt &t=tex_fmts[k];
				if( t.a_bits==8 && t.bits==16 ){ a8rgb8=k;continue; }
				if( t.bits>d || !t.a_bits || !t.rgb_bits || t.a_bits<max ) continue;
				if( t.a_bits==max && t.bits>=bits ) continue;
				pick=k;max=t.a_bits;bits=t.bits;
			}
			if( !hi && pick>=0 ) break;
		}
		if( pick<0 ) pick=a8rgb8;
		if( pick<0 ) g->texRGBAlphaFmt[hi]=g->primFmt;
		else g->texRGBAlphaFmt[hi]=tex_fmts[pick].fmt;
	}
	//texRGBMaskFmt...
	{
		int pick=-1,max=0,bits;
		for( int d=g->primFmt.dwRGBBitCount;d<=32;d+=8 ){
			for( int k=0;k<tex_fmts.size();++k ){
				const TexFmt &t=tex_fmts[k];
				if( !t.a_bits || !t.rgb_bits || t.rgb_bits<max ) continue;
				if( t.rgb_bits==max && t.bits>=bits ) continue;
				pick=k;max=t.rgb_bits;bits=t.bits;
			}
			if( !hi && pick>=0 ) break;
		}
		if( pick<0 ) g->texRGBMaskFmt[hi]=g->primFmt;
		else g->texRGBMaskFmt[hi]=tex_fmts[pick].fmt;
	}
}

gxScene *gxGraphics::createScene( int flags ){
	if( scene_set.size() ) return 0;

	if( runtime && runtime->getActiveRenderer()==GX_RENDERER_DIRECTX12 ){
		gxRendererDX12 *renderer=runtime->getDX12Renderer();
		if( !renderer ) return 0;
		gxScene *scene=d_new gxScene( this,back_canvas,renderer );
		scene_set.insert(scene);
		dummy_mesh=createMesh(8,12,0);
		return scene;
	}

	//get d3d
	if( dirDraw->QueryInterface( IID_IDirect3D7,(void**)&dir3d )>=0 ){
		//enum devices
		maxDevType=0;
		if( dir3d->EnumDevices( enumDevice,this )>=0 && maxDevType>1 ){
			//enum zbuffer formats
			zbuffFmt.dwZBufferBitDepth=0;
			if( dir3d->EnumZBufferFormats( dir3dDevDesc.deviceGUID,enumZbuffFormat,this )>=0 ){
				//create zbuff for back buffer
				if( back_canvas->attachZBuffer() ){
					//create 3d device
					if( dir3d->CreateDevice( dir3dDevDesc.deviceGUID,back_canvas->getSurface(),&dir3dDev )>=0 ){
						//enum texture formats
						tex_fmts.clear();
						if( dir3dDev->EnumTextureFormats( enumTextureFormat,this )>=0 ){
							pickTexFmts( this,0 );
							pickTexFmts( this,1 );
							tex_fmts.clear();
#ifdef BETA
							gx_runtime->debugLog( "Texture RGB format:" );
							debugPF( texRGBFmt );
							gx_runtime->debugLog( "Texture Alpha format:" );
							debugPF( texAlphaFmt );
							gx_runtime->debugLog( "Texture RGB Alpha format:" );
							debugPF( texRGBAlphaFmt );
							gx_runtime->debugLog( "Texture RGB Mask format:" );
							debugPF( texRGBMaskFmt );
							gx_runtime->debugLog( "Texture Primary format:" );
							debugPF( primFmt );
							string ts="ZBuffer Bit Depth:"+itoa( zbuffFmt.dwZBufferBitDepth );
							gx_runtime->debugLog( ts.c_str() );
#endif
							gxScene *scene=d_new gxScene( this,back_canvas );
							scene_set.insert( scene );

							dummy_mesh=createMesh( 8,12,0 );

							return scene;
						}
						dir3dDev->Release();
						dir3dDev=0;
					}
					back_canvas->releaseZBuffer();
				}
			}
		}
		dir3d->Release();
		dir3d=0;
	}
	return 0;
}

gxScene *gxGraphics::verifyScene( gxScene *s ){
	return scene_set.count( s ) ? s : 0;
}

void gxGraphics::freeScene( gxScene *scene ){
	if( !scene_set.erase( scene ) ) return;
	dummy_mesh=0;
	while( mesh_set.size() ) freeMesh( *mesh_set.begin() );
	back_canvas->releaseZBuffer();
	if( dir3dDev ){ dir3dDev->Release();dir3dDev=0; }
	if( dir3d ){ dir3d->Release();dir3d=0; }
	delete scene;
}

gxMesh *gxGraphics::createMesh( int max_verts,int max_tris,int flags ){

	if( runtime && runtime->getActiveRenderer()==GX_RENDERER_DIRECTX12 ){
		if( max_verts<=0 || max_tris<=0 || max_verts>65536 ) return 0;
		WORD *indices=d_new WORD[max_tris*3];
		if( !indices ) return 0;
		memset(indices,0,sizeof(WORD)*max_tris*3);
		gxMesh *mesh=d_new gxMesh(this,0,indices,max_verts,max_tris);
		mesh_set.insert(mesh);
		return mesh;
	}

	static const int VTXFMT=
	D3DFVF_XYZ|D3DFVF_NORMAL|D3DFVF_DIFFUSE|D3DFVF_TEX2|
	D3DFVF_TEXCOORDSIZE2(0)|D3DFVF_TEXCOORDSIZE2(1);

	int vbflags=0;

	//XP or less?
	if( runtime->osinfo.dwMajorVersion<6 ){
		vbflags|=D3DVBCAPS_WRITEONLY;
	}

	D3DVERTEXBUFFERDESC desc={ sizeof(desc),vbflags,VTXFMT,max_verts };

	IDirect3DVertexBuffer7 *buff;
	if( dir3d->CreateVertexBuffer( &desc,&buff,0 )<0 ) return 0;
	WORD *indices=d_new WORD[max_tris*3];
	gxMesh *mesh=d_new gxMesh( this,buff,indices,max_verts,max_tris );
	mesh_set.insert( mesh );
	return mesh;
}

gxMesh *gxGraphics::verifyMesh( gxMesh *m ){
	return mesh_set.count( m ) ? m : 0;
}

void gxGraphics::freeMesh( gxMesh *mesh ){
	if( mesh_set.erase( mesh ) ){
		gxRendererDX12 *renderer=runtime ? runtime->getDX12Renderer() : 0;
		if( renderer ) renderer->releaseMesh( mesh );
		delete mesh;
	}
}

#endif
