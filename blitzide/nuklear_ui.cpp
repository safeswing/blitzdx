#include "stdafx.h"
#include "nuklear_ui.h"
#include "mainframe.h"
#include "resource.h"
#include "prefs.h"
#include "editor.h"
#include "scene_builder.h"
#include "scene_script_runtime.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <vector>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <commdlg.h>

#define NK_INCLUDE_FIXED_TYPES
#define NK_INCLUDE_DEFAULT_ALLOCATOR
#define NK_INCLUDE_STANDARD_IO
#define NK_INCLUDE_STANDARD_VARARGS
#define NK_INCLUDE_VERTEX_BUFFER_OUTPUT
#define NK_INCLUDE_FONT_BAKING
#include "nuklear/nuklear.h"
extern "C" {
#include "nuklear/nuklear_d3d12.h"
}

using Microsoft::WRL::ComPtr;

namespace {
const wchar_t *SurfaceClass=L"BlitzDXNuklearSurface";
const wchar_t *ConsolePaneClass=L"BlitzDXConsolePane";
const UINT FrameCount=2;
const int TextLimit=1024*1024-1;
struct MenuItem{const char *label;UINT id;};
typedef SceneScriptField ScriptField;
struct SceneObject{string type,name;float x,y,z,rx,ry,rz,sx,sy,sz;vector<string> components;vector<bool> componentExpanded;vector<ScriptField> scriptFields;bool transformExpanded,childrenExpanded;int parentIndex,meshColliderTarget;float lightIntensity,lightRange,spotAngle,lightR,lightG,lightB,lightWidth,lightHeight,colliderRadius,colliderHeight,cameraFov,cameraNear,cameraFar;};

struct SurfaceState{
	MainFrame *frame;
	ComPtr<ID3D12Device> device;
	ComPtr<IDXGISwapChain3> swapChain;
	ComPtr<ID3D12CommandQueue> queue;
	ComPtr<ID3D12DescriptorHeap> rtvHeap;
	ComPtr<ID3D12CommandAllocator> allocators[FrameCount];
	ComPtr<ID3D12GraphicsCommandList> commandList;
	ComPtr<ID3D12Resource> targets[FrameCount];
	ComPtr<ID3D12Fence> fence;
	UINT64 fenceValues[FrameCount];
	HANDLE fenceEvent;
	UINT64 nextFenceValue;
	UINT rtvStride;
	int width,height;
	int pendingWidth,pendingHeight;
	struct nk_context *context;
	vector<char> text;
	string lastSyncedText;
	int textLength;
	int activeTab;
	bool viewportActive,createMenuOpen;
	int createCategory;
	bool gizmoDragging;
	float lastMouseX,lastMouseY;
	float gizmoDirX,gizmoDirY,gizmoAxisWorldLength;
	float cameraYaw,cameraPitch,cameraDistance,cameraPanX,cameraPanY,cameraPanZ;
	bool addComponentOpen;
	char componentSearch[128];
	bool assignColliderOpen;
	int assigningObject;
	bool hierarchyContextOpen,hierarchyRenameOpen,hierarchyDragging;
	int hierarchyContextTarget,hierarchyDragSource,hierarchyDropTarget;
	float hierarchyMenuX,hierarchyMenuY;
	char hierarchySearch[128],hierarchyRename[128];
	vector<SceneObject> scene;
	vector<SceneObject> playSnapshot;
	SceneScriptRuntime scriptRuntime;
	bool scenePlaying;
	ULONGLONG scriptFrameTime;
	int selectedObject,activeGizmoAxis;
	int gizmoMode;
	float lastMouseAngle;
	int cameraViewObject;
	bool projectTabActive,projectContextOpen;
	float projectMenuX,projectMenuY;
	string projectRoot,projectBrowsePath;
	string projectScriptsRoot;
	vector<string> projectScripts;
	bool projectScriptsDirty;
	string scenePath;
	bool focusEditor;
	bool initialized;
	bool compactChrome;
	bool reloadEditorNextFrame;
	bool rendering,resizePending;
	bool aboutOpen,settingsOpen;
	bool rendererOpen,commandLineOpen,findOpen,findReplaceMode;
	bool developerOpen,developerAuthenticated;
	bool alertOpen;
	nk_bool findMatchCase,findWholeWord,findPointCursor,rendererDX12;
	char commandLineText[1024],findText[512],replaceText[512],developerPassword[256];
	string findStatus,developerError,developerStatus;
	nk_bool optionAssociation,optionDirectSave,optionProfiling,optionNavigatorIcons;
	int optionBackups;
	string settingsError;
	SurfaceState(MainFrame *owner):frame(owner),fenceEvent(0),nextFenceValue(0),rtvStride(0),width(0),height(0),pendingWidth(0),pendingHeight(0),context(0),text(TextLimit+1),textLength(0),activeTab(-1),viewportActive(true),createMenuOpen(false),createCategory(0),gizmoDragging(false),lastMouseX(0),lastMouseY(0),gizmoDirX(1),gizmoDirY(0),gizmoAxisWorldLength(1.4f),cameraYaw(.78f),cameraPitch(.48f),cameraDistance(10),cameraPanX(0),cameraPanY(0),cameraPanZ(0),addComponentOpen(false),assignColliderOpen(false),assigningObject(-1),hierarchyContextOpen(false),hierarchyRenameOpen(false),hierarchyDragging(false),hierarchyContextTarget(-1),hierarchyDragSource(-1),hierarchyDropTarget(-1),hierarchyMenuX(0),hierarchyMenuY(0),selectedObject(-1),activeGizmoAxis(0),gizmoMode(0),lastMouseAngle(0),scenePlaying(false),scriptFrameTime(0),cameraViewObject(-1),projectTabActive(false),projectContextOpen(false),projectMenuX(0),projectMenuY(0),projectScriptsDirty(true),focusEditor(false),initialized(false),compactChrome(false),reloadEditorNextFrame(false),rendering(false),resizePending(false),aboutOpen(false),settingsOpen(false),rendererOpen(false),commandLineOpen(false),findOpen(false),findReplaceMode(false),developerOpen(false),developerAuthenticated(false),alertOpen(false),findMatchCase(false),findWholeWord(false),findPointCursor(true),rendererDX12(nk_true),optionAssociation(prefs.registerBBFileAssociation),optionDirectSave(prefs.saveDirectToBB),optionProfiling(prefs.debuggerProfilingEnabled),optionNavigatorIcons(prefs.navigatorUseIcons),optionBackups(prefs.edit_backup){
		memset(fenceValues,0,sizeof(fenceValues));memset(commandLineText,0,sizeof(commandLineText));memset(findText,0,sizeof(findText));memset(replaceText,0,sizeof(replaceText));memset(developerPassword,0,sizeof(developerPassword));memset(hierarchySearch,0,sizeof(hierarchySearch));memset(hierarchyRename,0,sizeof(hierarchyRename));memset(componentSearch,0,sizeof(componentSearch));char cwd[MAX_PATH]={0};if(GetCurrentDirectoryA(MAX_PATH,cwd)){projectRoot=cwd;projectBrowsePath=cwd;}text[0]=0;
	}
	~SurfaceState(){
		if(initialized) nk_d3d12_shutdown();
		if(fenceEvent) CloseHandle(fenceEvent);
	}
};

static SceneObject makeSceneObject(const char *type,int index){
	SceneObject o;o.type=type;o.name=string(type)+" "+std::to_string(index+1);o.x=(float)(index%3)*2.0f;o.y=0;o.z=0;o.rx=o.ry=o.rz=0;o.sx=o.sy=o.sz=1;o.transformExpanded=true;o.childrenExpanded=true;o.parentIndex=-1;o.meshColliderTarget=-1;o.lightIntensity=1;o.lightRange=10;o.spotAngle=45;o.lightR=o.lightG=o.lightB=1;o.lightWidth=o.lightHeight=1;o.colliderRadius=.5f;o.colliderHeight=2;o.cameraFov=60;o.cameraNear=.1f;o.cameraFar=1000;
	if(!strcmp(type,"Capsule"))o.components.push_back("CapsuleCollider");else if(!strcmp(type,"Circle"))o.components.push_back("SphereCollider");else if(!strcmp(type,"Camera"))o.components.push_back("Camera");else if(strcmp(type,"Empty"))o.components.push_back("BoxCollider");if(!o.components.empty())o.componentExpanded.push_back(true);
	return o;
}

static void addSceneComponent(SceneObject&o,const string&name,int objectIndex){
	if(find(o.components.begin(),o.components.end(),name)!=o.components.end())return;o.components.push_back(name);o.componentExpanded.push_back(true);if(name=="MeshCollider")o.meshColliderTarget=objectIndex;
}

static SceneObject makeLightObject(const char*type,int index){SceneObject o=makeSceneObject(type,index);o.name=string(type)+" "+std::to_string(index+1);o.components.clear();o.componentExpanded.clear();addSceneComponent(o,"Light",index);o.lightIntensity=1;o.lightRange=10;o.spotAngle=45;o.lightR=1;o.lightG=.94f;o.lightB=.82f;return o;}

struct V3{float x,y,z;V3():x(0),y(0),z(0){}V3(float X,float Y,float Z):x(X),y(Y),z(Z){}};
struct ScreenTri{float depth,x0,y0,x1,y1,x2,y2;nk_color color;};
static V3 add3(const V3&a,const V3&b){return V3(a.x+b.x,a.y+b.y,a.z+b.z);}
static V3 sub3(const V3&a,const V3&b){return V3(a.x-b.x,a.y-b.y,a.z-b.z);}
static V3 mul3(const V3&a,float v){return V3(a.x*v,a.y*v,a.z*v);}
static float dot3(const V3&a,const V3&b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static V3 transformPoint(const SceneObject&o,V3 p){
	p.x*=o.sx;p.y*=o.sy;p.z*=o.sz;
	const float k=3.1415926535f/180.0f;float cx=cosf(o.rx*k),sx=sinf(o.rx*k),cy=cosf(o.ry*k),sy=sinf(o.ry*k),cz=cosf(o.rz*k),sz=sinf(o.rz*k);
	V3 a(p.x,p.y*cx-p.z*sx,p.y*sx+p.z*cx);V3 b(a.x*cy+a.z*sy,a.y,-a.x*sy+a.z*cy);V3 c(b.x*cz-b.y*sz,b.x*sz+b.y*cz,b.z);return V3(c.x+o.x,c.y+o.y,c.z+o.z);
}
static V3 inverseTransformPoint(const SceneObject&o,V3 p){
	p=V3(p.x-o.x,p.y-o.y,p.z-o.z);const float k=3.1415926535f/180.0f;float cx=cosf(o.rx*k),sx=sinf(o.rx*k),cy=cosf(o.ry*k),sy=sinf(o.ry*k),cz=cosf(o.rz*k),sz=sinf(o.rz*k);
	V3 a(p.x*cz+p.y*sz,-p.x*sz+p.y*cz,p.z);V3 b(a.x*cy-a.z*sy,a.y,a.x*sy+a.z*cy);V3 c(b.x,b.y*cx+b.z*sx,-b.y*sx+b.z*cx);return V3(o.sx!=0?c.x/o.sx:0,o.sy!=0?c.y/o.sy:0,o.sz!=0?c.z/o.sz:0);
}
static V3 scenePointToWorld(const vector<SceneObject>&scene,int index,const V3&p,int depth=0){if(index<0||index>=(int)scene.size()||depth>(int)scene.size())return p;V3 q=transformPoint(scene[index],p);return scenePointToWorld(scene,scene[index].parentIndex,q,depth+1);}
static V3 worldPointToLocal(const vector<SceneObject>&scene,int index,const V3&p,int depth=0){if(index<0||index>=(int)scene.size()||depth>(int)scene.size())return p;V3 parentSpace=worldPointToLocal(scene,scene[index].parentIndex,p,depth+1);return inverseTransformPoint(scene[index],parentSpace);}
static bool canParentObject(const vector<SceneObject>&scene,int child,int parent){if(child<0||parent<0||child>=(int)scene.size()||parent>=(int)scene.size()||child==parent)return false;for(int i=parent,steps=0;i>=0&&i<(int)scene.size()&&steps++<=(int)scene.size();i=scene[i].parentIndex)if(i==child)return false;return true;}
static void parentObject(vector<SceneObject>&scene,int child,int parent){if(child<0||child>=(int)scene.size()||(parent>=0&&!canParentObject(scene,child,parent)))return;V3 world=scenePointToWorld(scene,child,V3(0,0,0));scene[child].parentIndex=parent;V3 local=parent<0?world:worldPointToLocal(scene,parent,world);scene[child].x=local.x;scene[child].y=local.y;scene[child].z=local.z;}
static void deleteSceneObject(SurfaceState*s,int index){if(index<0||index>=(int)s->scene.size())return;int parent=s->scene[index].parentIndex;for(int i=0;i<(int)s->scene.size();++i)if(i!=index&&s->scene[i].parentIndex==index)parentObject(s->scene,i,parent);s->scene.erase(s->scene.begin()+index);for(size_t i=0;i<s->scene.size();++i){if(s->scene[i].parentIndex==index)s->scene[i].parentIndex=-1;else if(s->scene[i].parentIndex>index)--s->scene[i].parentIndex;if(s->scene[i].meshColliderTarget==index)s->scene[i].meshColliderTarget=-1;else if(s->scene[i].meshColliderTarget>index)--s->scene[i].meshColliderTarget;}if(s->selectedObject==index)s->selectedObject=s->scene.empty()?-1:min(index,(int)s->scene.size()-1);else if(s->selectedObject>index)--s->selectedObject;if(s->cameraViewObject==index)s->cameraViewObject=-1;else if(s->cameraViewObject>index)--s->cameraViewObject;s->hierarchyContextTarget=-1;}
static bool containsInsensitive(const string&text,const char*needle){if(!needle||!*needle)return true;string a=text,b=needle;transform(a.begin(),a.end(),a.begin(),[](unsigned char c){return (char)tolower(c);});transform(b.begin(),b.end(),b.begin(),[](unsigned char c){return (char)tolower(c);});return a.find(b)!=string::npos;}
static string pathJoin(const string&a,const string&b){if(a.empty())return b;if(a[a.size()-1]=='\\'||a[a.size()-1]=='/')return a+b;return a+"\\"+b;}
static string leafName(const string&path){size_t p=path.find_last_of("\\/");return p==string::npos?path:path.substr(p+1);}
static string scriptComponentName(const string&component){string name=component.substr(7);string leaf=leafName(name);if(leaf.size()>=3&&_stricmp(leaf.c_str()+leaf.size()-3,".bb")==0)leaf.resize(leaf.size()-3);return leaf;}
static bool isScriptComponent(const string&component){return component.size()>7&&component.compare(0,7,"Script:")==0;}
static bool hasCameraComponent(const SceneObject&o){return o.type=="Camera"||find(o.components.begin(),o.components.end(),"Camera")!=o.components.end();}
static void collectProjectScripts(const string&root,const string&relative,int depth,vector<string>&files){if(depth>7||files.size()>=512)return;string folder=relative.empty()?root:pathJoin(root,relative),pattern=pathJoin(folder,"*");WIN32_FIND_DATAA data;HANDLE h=FindFirstFileA(pattern.c_str(),&data);if(h==INVALID_HANDLE_VALUE)return;do{if(!strcmp(data.cFileName,".")||!strcmp(data.cFileName,".."))continue;string rel=relative.empty()?data.cFileName:pathJoin(relative,data.cFileName);if(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY){string lower=data.cFileName;transform(lower.begin(),lower.end(),lower.begin(),[](unsigned char c){return (char)tolower(c);});if(lower==".git"||lower==".vs"||lower=="_release"||lower=="packages"||lower=="x64"||lower=="node_modules")continue;collectProjectScripts(root,rel,depth+1,files);}else{size_t dot=rel.find_last_of('.');if(dot!=string::npos&&_stricmp(rel.c_str()+dot,".bb")==0)files.push_back(rel);}}while(FindNextFileA(h,&data)&&files.size()<512);FindClose(h);}
static void refreshProjectScripts(SurfaceState*s){if(!s->projectScriptsDirty&&s->projectScriptsRoot==s->projectRoot)return;s->projectScripts.clear();collectProjectScripts(s->projectRoot,"",0,s->projectScripts);s->projectScriptsRoot=s->projectRoot;s->projectScriptsDirty=false;}
static void loadScriptFields(SceneObject&o,const string&root,const string&scriptPath){o.scriptFields.erase(remove_if(o.scriptFields.begin(),o.scriptFields.end(),[&](const ScriptField&field){return field.scriptPath==scriptPath;}),o.scriptFields.end());vector<ScriptField> fields;if(SceneScriptRuntime::loadFields(pathJoin(root,scriptPath),scriptPath,fields))o.scriptFields.insert(o.scriptFields.end(),fields.begin(),fields.end());}
static void refreshSceneScriptFields(SurfaceState*s){for(size_t i=0;i<s->scene.size();++i){SceneObject&o=s->scene[i];for(size_t c=0;c<o.components.size();++c){if(!isScriptComponent(o.components[c]))continue;string path=o.components[c].substr(7);vector<ScriptField> loaded;if(!SceneScriptRuntime::loadFields(pathJoin(s->projectRoot,path),path,loaded))continue;for(size_t f=0;f<loaded.size();++f)for(size_t old=0;old<o.scriptFields.size();++old)if(o.scriptFields[old].scriptPath==path&&o.scriptFields[old].name==loaded[f].name){loaded[f]=o.scriptFields[old];break;}o.scriptFields.erase(remove_if(o.scriptFields.begin(),o.scriptFields.end(),[&](const ScriptField&field){return field.scriptPath==path;}),o.scriptFields.end());o.scriptFields.insert(o.scriptFields.end(),loaded.begin(),loaded.end());}}}
static void updateSceneScripts(SurfaceState*s,float dt){for(size_t i=0;i<s->scene.size();++i){SceneObject&o=s->scene[i];for(size_t c=0;c<o.components.size();++c){if(!isScriptComponent(o.components[c]))continue;SceneScriptBinding binding;binding.filePath=pathJoin(s->projectRoot,o.components[c].substr(7));binding.instanceKey=std::to_string(i);binding.transform.x=o.x;binding.transform.y=o.y;binding.transform.z=o.z;binding.transform.rx=o.rx;binding.transform.ry=o.ry;binding.transform.rz=o.rz;binding.transform.sx=o.sx;binding.transform.sy=o.sy;binding.transform.sz=o.sz;for(size_t f=0;f<o.scriptFields.size();++f)if(o.scriptFields[f].scriptPath==o.components[c].substr(7))binding.fields.push_back(o.scriptFields[f]);if(!s->scriptRuntime.update(binding,dt))continue;o.x=binding.transform.x;o.y=binding.transform.y;o.z=binding.transform.z;o.rx=binding.transform.rx;o.ry=binding.transform.ry;o.rz=binding.transform.rz;o.sx=max(.01f,binding.transform.sx);o.sy=max(.01f,binding.transform.sy);o.sz=max(.01f,binding.transform.sz);for(size_t f=0;f<o.scriptFields.size();++f)if(o.scriptFields[f].scriptPath==o.components[c].substr(7))for(size_t b=0;b<binding.fields.size();++b)if(binding.fields[b].name==o.scriptFields[f].name)o.scriptFields[f]=binding.fields[b];}}}
struct CameraProjection{V3 eye,right,up,forward;float cx,cy,focal,nearClip,farClip;};
static V3 cross3(const V3&a,const V3&b){return V3(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}
static V3 normalize3(const V3&v);
static CameraProjection makeCameraProjection(SurfaceState*s,const struct nk_rect&r){
	CameraProjection c;float cp=cosf(s->cameraPitch),sp=sinf(s->cameraPitch),cyaw=cosf(s->cameraYaw),syaw=sinf(s->cameraYaw);V3 target(s->cameraPanX,s->cameraPanY,s->cameraPanZ);
	c.forward=V3(-cp*syaw,-sp,-cp*cyaw);c.right=V3(cyaw,0,-syaw);c.up=V3(-sp*syaw,cp,-sp*cyaw);c.eye=sub3(target,mul3(c.forward,s->cameraDistance));c.cx=r.x+r.w*.5f;c.cy=r.y+r.h*.53f;c.focal=min(r.w,r.h)*.9f;c.nearClip=1.25f;c.farClip=100000;return c;
}
static CameraProjection makeObjectCameraProjection(SurfaceState*s,const struct nk_rect&r,int index){CameraProjection c;V3 pos=scenePointToWorld(s->scene,index,V3(0,0,0)),forward=normalize3(sub3(scenePointToWorld(s->scene,index,V3(0,0,-1)),pos)),upHint=normalize3(sub3(scenePointToWorld(s->scene,index,V3(0,1,0)),pos));c.forward=forward;c.right=normalize3(cross3(forward,upHint));c.up=normalize3(cross3(c.right,c.forward));c.eye=pos;c.cx=r.x+r.w*.5f;c.cy=r.y+r.h*.5f;float fov=max(1.0f,min(179.0f,s->scene[index].cameraFov));c.focal=min(r.w,r.h)*.5f/tanf(fov*.00872664626f);c.nearClip=max(.01f,s->scene[index].cameraNear);c.farClip=max(c.nearClip+.01f,s->scene[index].cameraFar);return c;}
static bool projectPoint(const CameraProjection&c,const V3&p,float &x,float &y,float &depth){V3 q=sub3(p,c.eye);depth=dot3(q,c.forward);if(depth<c.nearClip||depth>c.farClip)return false;x=c.cx+dot3(q,c.right)*c.focal/depth;y=c.cy-dot3(q,c.up)*c.focal/depth;return true;}
static void drawWorldLine(struct nk_command_buffer*canvas,const CameraProjection&c,const V3&a,const V3&b,nk_color color,float thick){float za=dot3(sub3(a,c.eye),c.forward),zb=dot3(sub3(b,c.eye),c.forward),x1,y1,z1,x2,y2,z2;const float nearPlane=c.nearClip;if(za<nearPlane||zb<nearPlane||za>c.farClip||zb>c.farClip||!projectPoint(c,a,x1,y1,z1)||!projectPoint(c,b,x2,y2,z2))return;
	float dx=x2-x1,dy=y2-y1,t0=0,t1=1;float left=canvas->clip.x,top=canvas->clip.y,right=left+canvas->clip.w,bottom=top+canvas->clip.h;float p[4]={-dx,dx,-dy,dy},q[4]={x1-left,right-x1,y1-top,bottom-y1};for(int i=0;i<4;++i){if(fabsf(p[i])<.00001f){if(q[i]<0)return;}else{float t=q[i]/p[i];if(p[i]<0)t0=max(t0,t);else t1=min(t1,t);if(t0>t1)return;}}nk_stroke_line(canvas,x1+t0*dx,y1+t0*dy,x1+t1*dx,y1+t1*dy,thick,color);
}
static void drawCameraIcon(struct nk_command_buffer*canvas,const CameraProjection&camera,const vector<SceneObject>&scene,int index){V3 p[8]={V3(-.25f,-.18f,0),V3(.25f,-.18f,0),V3(.25f,.18f,0),V3(-.25f,.18f,0),V3(-.13f,-.1f,-.24f),V3(.13f,-.1f,-.24f),V3(.13f,.1f,-.24f),V3(-.13f,.1f,-.24f)};int e[12][2]={{0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}};nk_color col=nk_rgb(125,183,245);for(int i=0;i<12;++i)drawWorldLine(canvas,camera,scenePointToWorld(scene,index,p[e[i][0]]),scenePointToWorld(scene,index,p[e[i][1]]),col,2);V3 origin=scenePointToWorld(scene,index,V3(0,0,-.24f));V3 cone[4]={V3(-.55f,-.4f,-1.3f),V3(.55f,-.4f,-1.3f),V3(.55f,.4f,-1.3f),V3(-.55f,.4f,-1.3f)};for(int i=0;i<4;++i)drawWorldLine(canvas,camera,origin,scenePointToWorld(scene,index,cone[i]),nk_rgba(125,183,245,170),1.5f);}
static void drawGizmoArrow(struct nk_command_buffer*canvas,const CameraProjection&camera,const V3&origin,const V3&end,nk_color color,bool active){float x0,y0,d0,x1,y1,d1;if(!projectPoint(camera,origin,x0,y0,d0)||!projectPoint(camera,end,x1,y1,d1))return;float dx=x1-x0,dy=y1-y0,len=sqrtf(dx*dx+dy*dy);if(len<2)return;dx/=len;dy/=len;float bx=x1-dx*16,by=y1-dy*16,px=-dy*8,py=dx*8;if(active){nk_fill_triangle(canvas,x1,y1,bx+px*1.7f,by+py*1.7f,bx-px*1.7f,by-py*1.7f,nk_rgba(color.r,color.g,color.b,70));nk_fill_triangle(canvas,x1,y1,bx+px*1.25f,by+py*1.25f,bx-px*1.25f,by-py*1.25f,nk_rgba(color.r,color.g,color.b,135));}nk_fill_triangle(canvas,x1,y1,bx+px,by+py,bx-px,by-py,color);}
static void drawGizmoScaleHandle(struct nk_command_buffer*canvas,const CameraProjection&camera,const V3&end,nk_color color){float x,y,d;if(!projectPoint(camera,end,x,y,d))return;nk_fill_triangle(canvas,x,y-6,x+6,y,x,y+6,color);nk_fill_triangle(canvas,x,y-6,x-6,y,x,y+6,color);}
static bool isLightObject(const SceneObject&o){return o.type=="Spot Light"||o.type=="Rectangle Light"||o.type=="Directional Light";}
static bool hasLightComponent(const SceneObject&o){return isLightObject(o)||find(o.components.begin(),o.components.end(),"Light")!=o.components.end();}
static V3 normalize3(const V3&v){float n=sqrtf(dot3(v,v));return n>.0001f?mul3(v,1.0f/n):V3(0,1,0);}
static nk_color litFaceColor(SurfaceState*s,const SceneObject&object,const V3&a,const V3&b,const V3&c){
	V3 normal=normalize3(V3((b.y-a.y)*(c.z-a.z)-(b.z-a.z)*(c.y-a.y),(b.z-a.z)*(c.x-a.x)-(b.x-a.x)*(c.z-a.z),(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x)));V3 center=mul3(add3(add3(a,b),c),1.0f/3.0f);float lr=.32f,lg=.32f,lb=.32f;
	for(size_t i=0;i<s->scene.size();++i){const SceneObject&light=s->scene[i];if(!hasLightComponent(light))continue;float amount=0;V3 toLight;
		V3 lightPos=scenePointToWorld(s->scene,(int)i,V3(0,0,0));if(light.type=="Directional Light"){V3 direction=sub3(scenePointToWorld(s->scene,(int)i,V3(0,0,-1)),lightPos);toLight=mul3(normalize3(direction),-1);amount=light.lightIntensity*.75f;}
		else{V3 delta=sub3(lightPos,center);float distance=sqrtf(dot3(delta,delta));if(distance>=light.lightRange||distance<.001f)continue;toLight=mul3(delta,1.0f/distance);amount=light.lightIntensity/(1.0f+(distance/max(.1f,light.lightRange))*(distance/max(.1f,light.lightRange))*3.0f);if(light.type=="Spot Light"){V3 emit=normalize3(sub3(scenePointToWorld(s->scene,(int)i,V3(0,0,-1)),lightPos));float cone=dot3(mul3(toLight,-1),emit);if(cone<cosf(light.spotAngle*.00872664626f))continue;amount*=max(0.0f,min(1.0f,(cone-cosf(light.spotAngle*.00872664626f))/.2f));}}
		float diffuse=max(0.0f,dot3(normal,toLight));lr+=amount*diffuse*light.lightR;lg+=amount*diffuse*light.lightG;lb+=amount*diffuse*light.lightB;
	}
	float baseR=object.type=="Circle"?120:object.type=="Plane"?90:object.type=="Capsule"?105:100;float baseG=object.type=="Circle"?145:object.type=="Plane"?105:object.type=="Capsule"?125:135;float baseB=object.type=="Circle"?175:object.type=="Plane"?130:object.type=="Capsule"?165:185;
	return nk_rgb((int)min(255.0f,baseR*min(1.6f,lr)),(int)min(255.0f,baseG*min(1.6f,lg)),(int)min(255.0f,baseB*min(1.6f,lb)));
}

static bool saveScene(SurfaceState *s,bool saveAs){
	char path[MAX_PATH]={0};if(!s->scenePath.empty())strncpy_s(path,s->scenePath.c_str(),_TRUNCATE);
	if(saveAs||s->scenePath.empty()){
		OPENFILENAMEA ofn={};ofn.lStructSize=sizeof(ofn);ofn.hwndOwner=s->frame->GetSafeHwnd();ofn.lpstrFilter="BlitzDX Scene (*.bscene)\0*.bscene\0All Files (*.*)\0*.*\0";ofn.lpstrFile=path;ofn.nMaxFile=MAX_PATH;ofn.lpstrDefExt="bscene";ofn.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST;
		if(!GetSaveFileNameA(&ofn))return false;
	}
	ofstream out(path);if(!out)return false;out<<"BSCENE 5\n"<<s->scene.size()<<"\n";
	for(size_t i=0;i<s->scene.size();++i){const SceneObject &o=s->scene[i];out<<quoted(o.type)<<' '<<quoted(o.name)<<' '<<o.x<<' '<<o.y<<' '<<o.z<<' '<<o.rx<<' '<<o.ry<<' '<<o.rz<<' '<<o.sx<<' '<<o.sy<<' '<<o.sz<<' '<<o.parentIndex<<' '<<o.components.size();for(size_t c=0;c<o.components.size();++c)out<<' '<<quoted(o.components[c]);out<<' '<<o.meshColliderTarget<<' '<<o.lightIntensity<<' '<<o.lightRange<<' '<<o.spotAngle<<' '<<o.lightR<<' '<<o.lightG<<' '<<o.lightB<<' '<<o.lightWidth<<' '<<o.lightHeight<<' '<<o.colliderRadius<<' '<<o.colliderHeight<<' '<<o.cameraFov<<' '<<o.cameraNear<<' '<<o.cameraFar<<' '<<o.scriptFields.size();for(size_t f=0;f<o.scriptFields.size();++f)out<<' '<<quoted(o.scriptFields[f].scriptPath)<<' '<<quoted(o.scriptFields[f].name)<<' '<<(o.scriptFields[f].numeric?1:0)<<' '<<o.scriptFields[f].number<<' '<<quoted(string(o.scriptFields[f].text));out<<'\n';}
	if(!out)return false;s->scenePath=path;return true;
}

static bool playSceneBuild(SurfaceState *s){
	string root=s->projectRoot;
	if(!s->scenePath.empty()){size_t slash=s->scenePath.find_last_of("\\/");if(slash!=string::npos)root=s->scenePath.substr(0,slash);}
	if(root.empty())root=".";
	string buildDir=pathJoin(root,"Build");
	if(!CreateDirectoryA(buildDir.c_str(),0)&&GetLastError()!=ERROR_ALREADY_EXISTS){s->frame->showNuklearAlert("Scene Build","Could not create the project Build folder.");return false;}
	string base=s->scenePath.empty()?"BlitzDXScene":leafName(s->scenePath);size_t dot=base.find_last_of('.');if(dot!=string::npos)base.resize(dot);if(base.empty())base="BlitzDXScene";
	for(size_t i=0;i<base.size();++i)if(!isalnum((unsigned char)base[i])&&base[i]!='_'&&base[i]!='-')base[i]='_';
	string source=pathJoin(buildDir,base+"_SceneBuild.bb");
	vector<SceneBuildObject> objects;objects.reserve(s->scene.size());
	for(size_t i=0;i<s->scene.size();++i){const SceneObject &sourceObject=s->scene[i];SceneBuildObject object;object.type=sourceObject.type;object.components=sourceObject.components;object.parentIndex=sourceObject.parentIndex;object.x=sourceObject.x;object.y=sourceObject.y;object.z=sourceObject.z;object.rx=sourceObject.rx;object.ry=sourceObject.ry;object.rz=sourceObject.rz;object.sx=sourceObject.sx;object.sy=sourceObject.sy;object.sz=sourceObject.sz;object.lightIntensity=sourceObject.lightIntensity;object.lightRange=sourceObject.lightRange;object.spotAngle=sourceObject.spotAngle;object.lightR=sourceObject.lightR;object.lightG=sourceObject.lightG;object.lightB=sourceObject.lightB;object.cameraFov=sourceObject.cameraFov;object.cameraNear=sourceObject.cameraNear;object.cameraFar=sourceObject.cameraFar;objects.push_back(object);}
	string error;if(!SceneBuilder::writeBlitzBasic(source,"BlitzDX Scene",objects,error)){s->frame->showNuklearAlert("Scene Build",error);return false;}
	return s->frame->runNuklearGeneratedProgram(source);
}

static bool openScene(SurfaceState *s){
	char path[MAX_PATH]={0};OPENFILENAMEA ofn={};ofn.lStructSize=sizeof(ofn);ofn.hwndOwner=s->frame->GetSafeHwnd();ofn.lpstrFilter="BlitzDX Scene (*.bscene)\0*.bscene\0All Files (*.*)\0*.*\0";ofn.lpstrFile=path;ofn.nMaxFile=MAX_PATH;ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST;
	if(!GetOpenFileNameA(&ofn))return false;ifstream in(path);string magic;int version=0;size_t count=0;if(!(in>>magic>>version)||magic!="BSCENE"||(version<1||version>5)||!(in>>count)||count>100000)return false;
	vector<SceneObject> loaded;for(size_t i=0;i<count;++i){SceneObject o=makeSceneObject("Cube",(int)i);o.components.clear();o.componentExpanded.clear();if(!(in>>quoted(o.type)>>quoted(o.name)>>o.x>>o.y>>o.z>>o.rx>>o.ry>>o.rz>>o.sx>>o.sy>>o.sz))return false;if(version>=4&&!(in>>o.parentIndex))return false;if(version>=2){size_t componentCount=0;if(!(in>>componentCount)||componentCount>1000)return false;for(size_t c=0;c<componentCount;++c){string component;if(!(in>>quoted(component)))return false;o.components.push_back(component);o.componentExpanded.push_back(true);}}else{if(o.type=="Capsule")o.components.push_back("CapsuleCollider");else if(o.type=="Circle")o.components.push_back("SphereCollider");else if(o.type!="Empty"&&!isLightObject(o))o.components.push_back("BoxCollider");if(!o.components.empty())o.componentExpanded.push_back(true);}if(version>=3&&!(in>>o.meshColliderTarget>>o.lightIntensity>>o.lightRange>>o.spotAngle>>o.lightR>>o.lightG>>o.lightB>>o.lightWidth>>o.lightHeight>>o.colliderRadius>>o.colliderHeight))return false;if(version>=5){size_t fieldCount=0;if(!(in>>o.cameraFov>>o.cameraNear>>o.cameraFar>>fieldCount)||fieldCount>10000)return false;for(size_t f=0;f<fieldCount;++f){ScriptField field;int numeric=0;string fieldText;if(!(in>>quoted(field.scriptPath)>>quoted(field.name)>>numeric>>field.number>>quoted(fieldText)))return false;strncpy_s(field.text,fieldText.c_str(),_TRUNCATE);field.numeric=numeric!=0;o.scriptFields.push_back(field);}}loaded.push_back(o);}
	s->scene.swap(loaded);s->selectedObject=s->scene.empty()?-1:0;s->cameraViewObject=-1;s->scenePath=path;return true;
}

static void drawViewport(SurfaceState *s,float height){
	struct nk_context *ctx=s->context;
	nk_layout_row_static(ctx,30,90,3);
	if(nk_button_label(ctx,"+ Create")){s->createCategory=0;s->createMenuOpen=!s->createMenuOpen;}
	if(nk_button_label(ctx,"Open Scene")){if(!openScene(s))s->frame->showNuklearAlert("Scene", "Could not open that .bscene file.");}
	if(nk_button_label(ctx,"Save Scene")){if(!saveScene(s,false))s->frame->showNuklearAlert("Scene", "Could not save the .bscene file.");}
	nk_layout_row_dynamic(ctx,28,5);if(nk_option_label(ctx,"Move",s->gizmoMode==0))s->gizmoMode=0;if(nk_option_label(ctx,"Rotate",s->gizmoMode==1))s->gizmoMode=1;if(nk_option_label(ctx,"Scale",s->gizmoMode==2))s->gizmoMode=2;if(nk_button_label(ctx,s->scenePlaying?"Stop":"Play")){if(!s->scenePlaying){s->frame->saveNuklearFiles();refreshSceneScriptFields(s);s->playSnapshot=s->scene;s->scriptRuntime.beginPlay();s->scenePlaying=true;s->scriptFrameTime=GetTickCount64();}else{s->scenePlaying=false;s->scriptRuntime.stop();s->scene.swap(s->playSnapshot);s->playSnapshot.clear();if(s->selectedObject>=(int)s->scene.size())s->selectedObject=s->scene.empty()?-1:(int)s->scene.size()-1;if(s->cameraViewObject>=(int)s->scene.size())s->cameraViewObject=-1;}}if(nk_button_label(ctx,"Play (Build)"))playSceneBuild(s);
	if(s->scenePlaying){ULONGLONG now=GetTickCount64();float dt=(float)(now-s->scriptFrameTime)/1000.0f;s->scriptFrameTime=now;updateSceneScripts(s,max(0.0f,min(.1f,dt)));}
	if(s->createMenuOpen){
		if(nk_popup_begin(ctx,NK_POPUP_STATIC,"Create",NK_WINDOW_BORDER|NK_WINDOW_TITLE,nk_rect(18,126,250,300))){
			if(s->createCategory==0){nk_layout_row_dynamic(ctx,30,1);if(nk_button_label(ctx,"Models  >"))s->createCategory=1;nk_layout_row_dynamic(ctx,30,1);if(nk_button_label(ctx,"Lights  >"))s->createCategory=2;}
			else{nk_layout_row_dynamic(ctx,26,1);if(nk_button_label(ctx,"< Back"))s->createCategory=0;const char *models[]={"Empty","Cube","Plane","Circle","Capsule","Camera"};const char *lights[]={"Spot Light","Rectangle Light","Directional Light"};const char **items=s->createCategory==1?models:lights;int count=s->createCategory==1?6:3;for(int i=0;i<count;++i){nk_layout_row_dynamic(ctx,30,1);if(nk_button_label(ctx,items[i])){int objectIndex=(int)s->scene.size();if(s->createCategory==1)s->scene.push_back(makeSceneObject(items[i],objectIndex));else s->scene.push_back(makeLightObject(items[i],objectIndex));s->selectedObject=(int)s->scene.size()-1;s->createMenuOpen=false;nk_popup_close(ctx);}}
			}
			nk_popup_end(ctx);
		}else s->createMenuOpen=false;
	}
	float usable=max(80.0f,height-35);
	nk_layout_row_begin(ctx,NK_DYNAMIC,usable,3);nk_layout_row_push(ctx,0.21f);
	if(nk_group_begin(ctx,"Hierarchy",NK_WINDOW_BORDER)){
		nk_layout_row_dynamic(ctx,25,1);nk_label(ctx,"HIERARCHY",NK_TEXT_LEFT);nk_layout_row_dynamic(ctx,28,1);nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,s->hierarchySearch,sizeof(s->hierarchySearch),nk_filter_default);nk_rule_horizontal(ctx,nk_rgb(60,67,78),false);
		struct nk_rect itemRects[512];int visibleIndices[512],visibleCount=0;for(size_t i=0;i<s->scene.size()&&visibleCount<512;++i){SceneObject&o=s->scene[i];if(!containsInsensitive(o.name,s->hierarchySearch))continue;int depth=0;bool hidden=false;for(int p=o.parentIndex,steps=0;p>=0&&p<(int)s->scene.size()&&steps++<(int)s->scene.size();p=s->scene[p].parentIndex){++depth;if(!s->hierarchySearch[0]&&!s->scene[p].childrenExpanded)hidden=true;}if(hidden)continue;bool hasChildren=false;for(size_t child=0;child<s->scene.size();++child)if(s->scene[child].parentIndex==(int)i){hasChildren=true;break;}string label(depth*2,' ');label+=hasChildren?(o.childrenExpanded?"v ":"> "):"  ";label+=o.name;nk_layout_row_dynamic(ctx,25,1);itemRects[visibleCount]=nk_widget_bounds(ctx);visibleIndices[visibleCount]=(int)i;nk_bool selected=(int)i==s->selectedObject;if(nk_selectable_label(ctx,label.c_str(),NK_TEXT_LEFT,&selected)){float arrowX=itemRects[visibleCount].x+depth*16+23;if(hasChildren&&ctx->input.mouse.pos.x<=arrowX)o.childrenExpanded=!o.childrenExpanded;else s->selectedObject=(int)i;}
			if(nk_input_is_mouse_pressed(&ctx->input,NK_BUTTON_RIGHT)&&nk_input_is_mouse_hovering_rect(&ctx->input,itemRects[visibleCount])){s->hierarchyContextTarget=(int)i;s->hierarchyMenuX=min(ctx->input.mouse.pos.x,max(0.0f,(float)s->width-250));s->hierarchyMenuY=min(ctx->input.mouse.pos.y,max(0.0f,(float)s->height-165));s->hierarchyContextOpen=true;s->hierarchyRenameOpen=false;}
			if(nk_input_is_mouse_pressed(&ctx->input,NK_BUTTON_LEFT)&&nk_input_is_mouse_hovering_rect(&ctx->input,itemRects[visibleCount])){s->hierarchyDragSource=(int)i;s->hierarchyDropTarget=-1;s->hierarchyDragging=false;}
			if(s->hierarchyDragSource>=0&&nk_input_is_mouse_down(&ctx->input,NK_BUTTON_LEFT)){float dx=ctx->input.mouse.pos.x-ctx->input.mouse.buttons[NK_BUTTON_LEFT].clicked_pos.x,dy=ctx->input.mouse.pos.y-ctx->input.mouse.buttons[NK_BUTTON_LEFT].clicked_pos.y;if(dx*dx+dy*dy>64)s->hierarchyDragging=true;if(s->hierarchyDragging&&nk_input_is_mouse_hovering_rect(&ctx->input,itemRects[visibleCount]))s->hierarchyDropTarget=(int)i;}
			++visibleCount;
		}
		if(s->hierarchyDragSource>=0&&nk_input_is_mouse_released(&ctx->input,NK_BUTTON_LEFT)){if(s->hierarchyDragging&&canParentObject(s->scene,s->hierarchyDragSource,s->hierarchyDropTarget))parentObject(s->scene,s->hierarchyDragSource,s->hierarchyDropTarget);s->hierarchyDragSource=-1;s->hierarchyDropTarget=-1;s->hierarchyDragging=false;}
		if(s->hierarchyDragging&&s->hierarchyDropTarget>=0){nk_layout_row_dynamic(ctx,22,1);string hint="Drop to parent under "+s->scene[s->hierarchyDropTarget].name;nk_label(ctx,hint.c_str(),NK_TEXT_LEFT);}
	}nk_group_end(ctx);
	nk_layout_row_push(ctx,0.56f);
	if(nk_group_begin(ctx,"Scene Viewport",NK_WINDOW_BORDER|NK_WINDOW_NO_SCROLLBAR)){
		nk_layout_row_dynamic(ctx,usable-8,1);struct nk_rect r=nk_widget_bounds(ctx);struct nk_command_buffer *canvas=nk_window_get_canvas(ctx);
		nk_fill_rect(canvas,r,2,nk_rgb(28,34,43));struct nk_rect previousClip=canvas->clip;nk_push_scissor(canvas,r);CameraProjection camera=makeCameraProjection(s,r);bool overView=nk_input_is_mouse_hovering_rect(&ctx->input,r)!=0;
		if(overView){if(nk_input_is_mouse_down(&ctx->input,NK_BUTTON_RIGHT)){s->cameraYaw+=ctx->input.mouse.delta.x*.009f;s->cameraPitch=max(.22f,min(1.42f,s->cameraPitch+ctx->input.mouse.delta.y*.009f));}if(nk_input_is_mouse_down(&ctx->input,NK_BUTTON_MIDDLE)){float unit=s->cameraDistance/camera.focal;s->cameraPanX-=unit*(ctx->input.mouse.delta.x*camera.right.x-ctx->input.mouse.delta.y*camera.up.x);s->cameraPanY+=unit*ctx->input.mouse.delta.y*camera.up.y;s->cameraPanZ-=unit*(ctx->input.mouse.delta.x*camera.right.z-ctx->input.mouse.delta.y*camera.up.z);}if(fabsf(ctx->input.mouse.scroll_delta.y)>.001f)s->cameraDistance=max(1.25f,min(80.0f,s->cameraDistance*powf(.82f,ctx->input.mouse.scroll_delta.y)));}
		camera=makeCameraProjection(s,r);if(s->cameraViewObject>=0&&s->cameraViewObject<(int)s->scene.size()&&hasCameraComponent(s->scene[s->cameraViewObject]))camera=makeObjectCameraProjection(s,r,s->cameraViewObject);
		float axisLength=min(30.0f,max(8.0f,s->cameraDistance*2.0f));
		vector<V3> centers(s->scene.size());vector<float> centerX(s->scene.size()),centerY(s->scene.size());
		for(size_t i=0;i<s->scene.size();++i){SceneObject &o=s->scene[i];centers[i]=scenePointToWorld(s->scene,(int)i,V3(0,0,0));float px,py,depth;if(!projectPoint(camera,centers[i],px,py,depth))continue;centerX[i]=px;centerY[i]=py;
			if(hasLightComponent(o)){nk_color lightColor=nk_rgb((int)(255*o.lightR),(int)(255*o.lightG),(int)(255*o.lightB));nk_fill_circle(canvas,nk_rect(px-7,py-7,14,14),lightColor);nk_stroke_circle(canvas,nk_rect(px-9,py-9,18,18),2,nk_rgb(255,229,135));if(isLightObject(o)){V3 emit=normalize3(sub3(scenePointToWorld(s->scene,(int)i,V3(0,0,-1)),centers[i]));float length=o.type=="Directional Light"?axisLength:4.0f;drawWorldLine(canvas,camera,centers[i],add3(centers[i],mul3(emit,length)),nk_rgb(255,221,112),2);if(o.type=="Spot Light"){V3 side=normalize3(sub3(scenePointToWorld(s->scene,(int)i,V3(1,0,0)),centers[i]));float a=o.spotAngle*.00872664626f;V3 left=normalize3(add3(mul3(emit,cosf(a)),mul3(side,sinf(a)))),right=normalize3(sub3(mul3(emit,cosf(a)),mul3(side,sinf(a))));drawWorldLine(canvas,camera,centers[i],add3(centers[i],mul3(left,length)),nk_rgb(255,221,112),1);drawWorldLine(canvas,camera,centers[i],add3(centers[i],mul3(right,length)),nk_rgb(255,221,112),1);}continue;}}if(o.type=="Camera"){drawCameraIcon(canvas,camera,s->scene,(int)i);continue;}
			nk_color col=(int)i==s->selectedObject?nk_rgb(135,190,255):nk_rgb(190,201,218);bool meshOutline=false;for(size_t owner=0;owner<s->scene.size();++owner)for(size_t ci=0;ci<s->scene[owner].components.size();++ci)if(s->scene[owner].components[ci]=="MeshCollider"&&s->scene[owner].meshColliderTarget==(int)i)meshOutline=true;if(meshOutline)col=nk_rgb(91,239,126);vector<V3> vertices,triangles;vector<pair<int,int>> edges;
			if(o.type=="Cube"){vertices.push_back(V3(-.5f,-.5f,-.5f));vertices.push_back(V3(.5f,-.5f,-.5f));vertices.push_back(V3(.5f,.5f,-.5f));vertices.push_back(V3(-.5f,.5f,-.5f));vertices.push_back(V3(-.5f,-.5f,.5f));vertices.push_back(V3(.5f,-.5f,.5f));vertices.push_back(V3(.5f,.5f,.5f));vertices.push_back(V3(-.5f,.5f,.5f));int e[12][2]={{0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}};int f[12][3]={{0,2,1},{0,3,2},{4,5,6},{4,6,7},{0,1,5},{0,5,4},{1,2,6},{1,6,5},{2,3,7},{2,7,6},{3,0,4},{3,4,7}};for(int k=0;k<12;++k)edges.push_back(make_pair(e[k][0],e[k][1]));for(int k=0;k<12;++k){triangles.push_back(vertices[f[k][0]]);triangles.push_back(vertices[f[k][1]]);triangles.push_back(vertices[f[k][2]]);}}
			else if(o.type=="Plane"){vertices.push_back(V3(-.5f,0,-.5f));vertices.push_back(V3(.5f,0,-.5f));vertices.push_back(V3(.5f,0,.5f));vertices.push_back(V3(-.5f,0,.5f));for(int k=0;k<4;++k)edges.push_back(make_pair(k,(k+1)%4));triangles.push_back(vertices[0]);triangles.push_back(vertices[2]);triangles.push_back(vertices[1]);triangles.push_back(vertices[0]);triangles.push_back(vertices[3]);triangles.push_back(vertices[2]);}
			else if(o.type=="Circle"){vertices.push_back(V3(0,0,0));for(int k=0;k<32;++k){float a=6.2831853f*k/32;vertices.push_back(V3(cosf(a)*.5f,0,sinf(a)*.5f));}for(int k=1;k<=32;++k){edges.push_back(make_pair(k,k==32?1:k+1));triangles.push_back(vertices[0]);triangles.push_back(vertices[k==32?1:k+1]);triangles.push_back(vertices[k]);}}
			else if(o.type=="Capsule"){const int ringCount=6,segments=16;float ys[ringCount]={-.8f,-.65f,-.3f,.3f,.65f,.8f},radii[ringCount]={0,.23f,.3f,.3f,.23f,0};vertices.push_back(V3(0,ys[0],0));for(int ring=1;ring<ringCount-1;++ring)for(int k=0;k<segments;++k){float a=6.2831853f*k/segments;vertices.push_back(V3(cosf(a)*radii[ring],ys[ring],sinf(a)*radii[ring]));}int top=(int)vertices.size();vertices.push_back(V3(0,ys[ringCount-1],0));for(int ring=0;ring<ringCount-2;++ring){int baseA=ring==0?0:1+(ring-1)*segments;int baseB=1+ring*segments;if(ring==0){for(int k=0;k<segments;++k){int a=baseB+k,b=baseB+(k+1)%segments;edges.push_back(make_pair(0,a));triangles.push_back(vertices[0]);triangles.push_back(vertices[b]);triangles.push_back(vertices[a]);}}else{for(int k=0;k<segments;++k){int a=baseA+k,b=baseA+(k+1)%segments,c=baseB+k,d=baseB+(k+1)%segments;edges.push_back(make_pair(a,c));edges.push_back(make_pair(a,b));triangles.push_back(vertices[a]);triangles.push_back(vertices[b]);triangles.push_back(vertices[c]);triangles.push_back(vertices[b]);triangles.push_back(vertices[d]);triangles.push_back(vertices[c]);}}}int last=1+(ringCount-3)*segments;for(int k=0;k<segments;++k){int a=last+k,b=last+(k+1)%segments;edges.push_back(make_pair(a,top));triangles.push_back(vertices[a]);triangles.push_back(vertices[b]);triangles.push_back(vertices[top]);}}
			vector<ScreenTri> projected;for(size_t k=0;k+2<triangles.size();k+=3){V3 a=scenePointToWorld(s->scene,(int)i,triangles[k]),b=scenePointToWorld(s->scene,(int)i,triangles[k+1]),c=scenePointToWorld(s->scene,(int)i,triangles[k+2]);V3 normal((b.y-a.y)*(c.z-a.z)-(b.z-a.z)*(c.y-a.y),(b.z-a.z)*(c.x-a.x)-(b.x-a.x)*(c.z-a.z),(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x));V3 center=mul3(add3(add3(a,b),c),1.0f/3.0f);if(dot3(normal,sub3(camera.eye,center))<=0)continue;ScreenTri t;float da,db,dc;if(projectPoint(camera,a,t.x0,t.y0,da)&&projectPoint(camera,b,t.x1,t.y1,db)&&projectPoint(camera,c,t.x2,t.y2,dc)){t.depth=(da+db+dc)/3;t.color=litFaceColor(s,o,a,b,c);projected.push_back(t);}}
			sort(projected.begin(),projected.end(),[](const ScreenTri&a,const ScreenTri&b){return a.depth>b.depth;});for(size_t k=0;k<projected.size();++k)nk_fill_triangle(canvas,projected[k].x0,projected[k].y0,projected[k].x1,projected[k].y1,projected[k].x2,projected[k].y2,projected[k].color);
			for(size_t k=0;k<edges.size();++k)drawWorldLine(canvas,camera,scenePointToWorld(s->scene,(int)i,vertices[edges[k].first]),scenePointToWorld(s->scene,(int)i,vertices[edges[k].second]),col,(int)i==s->selectedObject?2:1);
		}
		if(overView&&nk_input_is_mouse_pressed(&ctx->input,NK_BUTTON_LEFT)){
			float mx=ctx->input.mouse.pos.x,my=ctx->input.mouse.pos.y;int hit=-1;for(int i=(int)s->scene.size()-1;i>=0;--i)if(i<(int)centerX.size()&&fabsf(mx-centerX[i])<24&&fabsf(my-centerY[i])<24){hit=i;break;}if(hit>=0)s->selectedObject=hit;
			if(s->selectedObject>=0&&s->selectedObject<(int)s->scene.size()){V3 origin=centers[s->selectedObject];float ox,oy,od;if(projectPoint(camera,origin,ox,oy,od)){V3 axis[3]={V3(1,0,0),V3(0,1,0),V3(0,0,1)};int chosen=-1;float nearest=11,bestX=1,bestY=0,ex,ey,ed;
				if(s->gizmoMode==1){for(int a=0;a<3;++a){for(int k=0;k<48;++k){float t0=6.2831853f*k/48,t1=6.2831853f*(k+1)/48;V3 p0,p1;if(a==0){p0=V3(0,cosf(t0)*1.25f,sinf(t0)*1.25f);p1=V3(0,cosf(t1)*1.25f,sinf(t1)*1.25f);}else if(a==1){p0=V3(cosf(t0)*1.25f,0,sinf(t0)*1.25f);p1=V3(cosf(t1)*1.25f,0,sinf(t1)*1.25f);}else{p0=V3(cosf(t0)*1.25f,sinf(t0)*1.25f,0);p1=V3(cosf(t1)*1.25f,sinf(t1)*1.25f,0);}float x0,y0,z0,x1,y1,z1;if(!projectPoint(camera,add3(origin,p0),x0,y0,z0)||!projectPoint(camera,add3(origin,p1),x1,y1,z1))continue;float vx=x1-x0,vy=y1-y0,len=vx*vx+vy*vy,t=len>0?max(0.0f,min(1.0f,((mx-x0)*vx+(my-y0)*vy)/len)):0;float dist=sqrtf((mx-x0-vx*t)*(mx-x0-vx*t)+(my-y0-vy*t)*(my-y0-vy*t));if(dist<nearest){nearest=dist;chosen=a;}}}if(chosen>=0)s->lastMouseAngle=atan2f(my-oy,mx-ox);}
				else{for(int a=0;a<3;++a){if(projectPoint(camera,add3(origin,mul3(axis[a],1.8f)),ex,ey,ed)){float vx=ex-ox,vy=ey-oy,len=vx*vx+vy*vy,t=len>0?max(0.0f,min(1.0f,((mx-ox)*vx+(my-oy)*vy)/len)):0;float dist=sqrtf((mx-ox-vx*t)*(mx-ox-vx*t)+(my-oy-vy*t)*(my-oy-vy*t));if(dist<nearest){nearest=dist;chosen=a;bestX=vx;bestY=vy;}}}}
				if(chosen>=0){s->activeGizmoAxis=chosen;s->gizmoDirX=bestX;s->gizmoDirY=bestY;s->gizmoAxisWorldLength=1.8f;s->gizmoDragging=true;s->lastMouseX=mx;s->lastMouseY=my;}}}
		}
		if(s->gizmoDragging){if(nk_input_is_mouse_down(&ctx->input,NK_BUTTON_LEFT)&&s->selectedObject>=0&&(int)s->scene.size()>s->selectedObject&&overView){float mx=ctx->input.mouse.pos.x,my=ctx->input.mouse.pos.y;float dx=mx-s->lastMouseX,dy=my-s->lastMouseY;SceneObject &o=s->scene[s->selectedObject];if(s->gizmoMode==1){V3 p=scenePointToWorld(s->scene,s->selectedObject,V3(0,0,0));float px,py,pd;if(projectPoint(camera,p,px,py,pd)){float angle=atan2f(my-py,mx-px),delta=angle-s->lastMouseAngle;while(delta>3.14159265f)delta-=6.2831853f;while(delta< -3.14159265f)delta+=6.2831853f;if(s->activeGizmoAxis==0)o.rx+=delta*57.29578f;else if(s->activeGizmoAxis==1)o.ry+=delta*57.29578f;else o.rz+=delta*57.29578f;s->lastMouseAngle=angle;}}
			else{float denom=s->gizmoDirX*s->gizmoDirX+s->gizmoDirY*s->gizmoDirY;float amount=denom>.001f?(dx*s->gizmoDirX+dy*s->gizmoDirY)*s->gizmoAxisWorldLength/denom:0;if(s->gizmoMode==0){V3 axis=s->activeGizmoAxis==0?V3(1,0,0):s->activeGizmoAxis==1?V3(0,1,0):V3(0,0,1);V3 desired=add3(centers[s->selectedObject],mul3(axis,amount));V3 local=o.parentIndex<0?desired:worldPointToLocal(s->scene,o.parentIndex,desired);o.x=local.x;o.y=local.y;o.z=local.z;}else{float scaleDelta=amount*.5f;if(s->activeGizmoAxis==0)o.sx=max(.01f,o.sx+scaleDelta);else if(s->activeGizmoAxis==1)o.sy=max(.01f,o.sy+scaleDelta);else o.sz=max(.01f,o.sz+scaleDelta);}}s->lastMouseX=mx;s->lastMouseY=my;}else if(!nk_input_is_mouse_down(&ctx->input,NK_BUTTON_LEFT))s->gizmoDragging=false;}
		if(s->selectedObject>=0&&s->selectedObject<(int)s->scene.size()){V3 p=scenePointToWorld(s->scene,s->selectedObject,V3(0,0,0));float x,y,d;if(projectPoint(camera,p,x,y,d)){V3 axis[3]={V3(1,0,0),V3(0,1,0),V3(0,0,1)};nk_color colors[3]={nk_rgb(235,91,91),nk_rgb(112,210,130),nk_rgb(100,155,255)};if(s->gizmoMode==1){for(int a=0;a<3;++a){for(int k=0;k<48;++k){float t0=6.2831853f*k/48,t1=6.2831853f*(k+1)/48;V3 p0,p1;if(a==0){p0=V3(0,cosf(t0)*1.25f,sinf(t0)*1.25f);p1=V3(0,cosf(t1)*1.25f,sinf(t1)*1.25f);}else if(a==1){p0=V3(cosf(t0)*1.25f,0,sinf(t0)*1.25f);p1=V3(cosf(t1)*1.25f,0,sinf(t1)*1.25f);}else{p0=V3(cosf(t0)*1.25f,sinf(t0)*1.25f,0);p1=V3(cosf(t1)*1.25f,sinf(t1)*1.25f,0);}V3 a0=add3(p,p0),a1=add3(p,p1);if(a==s->activeGizmoAxis){nk_color glow=a==0?nk_rgba(255,55,55,50):a==1?nk_rgba(55,255,90,50):nk_rgba(65,135,255,50);nk_color haze=a==0?nk_rgba(255,70,70,115):a==1?nk_rgba(70,255,105,115):nk_rgba(85,155,255,115);drawWorldLine(canvas,camera,a0,a1,glow,12);drawWorldLine(canvas,camera,a0,a1,haze,7);drawWorldLine(canvas,camera,a0,a1,colors[a],4);}else drawWorldLine(canvas,camera,a0,a1,colors[a],2);}}}else{for(int a=0;a<3;++a){V3 end=add3(p,mul3(axis[a],1.8f));if(a==s->activeGizmoAxis){nk_color glow=a==0?nk_rgba(255,55,55,55):a==1?nk_rgba(55,255,90,55):nk_rgba(65,135,255,55);nk_color haze=a==0?nk_rgba(255,70,70,120):a==1?nk_rgba(70,255,105,120):nk_rgba(85,155,255,120);drawWorldLine(canvas,camera,p,end,glow,14);drawWorldLine(canvas,camera,p,end,haze,9);drawWorldLine(canvas,camera,p,end,colors[a],5);}else drawWorldLine(canvas,camera,p,end,colors[a],3);if(s->gizmoMode==0)drawGizmoArrow(canvas,camera,p,end,colors[a],a==s->activeGizmoAxis);else drawGizmoScaleHandle(canvas,camera,end,colors[a]);}}nk_fill_circle(canvas,nk_rect(x-5,y-5,10,10),nk_rgb(237,241,248));}}
		string hint=s->gizmoMode==0?"Move: drag arrow   1 Move   2 Rotate   3 Scale":s->gizmoMode==1?"Rotate: drag ring   1 Move   2 Rotate   3 Scale":"Scale: drag handle   1 Move   2 Rotate   3 Scale";nk_push_scissor(canvas,previousClip);nk_layout_row_dynamic(ctx,20,1);nk_label(ctx,hint.c_str(),NK_TEXT_LEFT);
	}nk_group_end(ctx);
	nk_layout_row_push(ctx,0.23f);
	if(nk_group_begin(ctx,"Inspector",NK_WINDOW_BORDER)){nk_layout_row_dynamic(ctx,25,1);nk_label(ctx,"INSPECTOR",NK_TEXT_LEFT);if(s->selectedObject>=0&&s->selectedObject<(int)s->scene.size()){SceneObject &o=s->scene[s->selectedObject];nk_layout_row_dynamic(ctx,28,1);nk_label(ctx,o.name.c_str(),NK_TEXT_LEFT);
		nk_layout_row_dynamic(ctx,26,1);if(nk_button_label(ctx,o.transformExpanded?"v  Transform":">  Transform"))o.transformExpanded=!o.transformExpanded;if(o.transformExpanded){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Position X",-10000,&o.x,10000,.1f,.1f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Position Y",-10000,&o.y,10000,.1f,.1f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Position Z",-10000,&o.z,10000,.1f,.1f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Rotation X",-3600,&o.rx,3600,1,1);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Rotation Y",-3600,&o.ry,3600,1,1);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Rotation Z",-3600,&o.rz,3600,1,1);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Scale X",.01f,&o.sx,1000,.1f,.1f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Scale Y",.01f,&o.sy,1000,.1f,.1f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Scale Z",.01f,&o.sz,1000,.1f,.1f);}
		nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Move Gizmo",NK_TEXT_LEFT);nk_layout_row_dynamic(ctx,26,3);if(nk_button_label(ctx,s->activeGizmoAxis==0?"[ X ]":"X"))s->activeGizmoAxis=0;if(nk_button_label(ctx,s->activeGizmoAxis==1?"[ Y ]":"Y"))s->activeGizmoAxis=1;if(nk_button_label(ctx,s->activeGizmoAxis==2?"[ Z ]":"Z"))s->activeGizmoAxis=2;
		nk_layout_row_dynamic(ctx,26,2);if(nk_button_label(ctx,"- 0.25")){if(s->activeGizmoAxis==0)o.x-=.25f;else if(s->activeGizmoAxis==1)o.y-=.25f;else o.z-=.25f;}if(nk_button_label(ctx,"+ 0.25")){if(s->activeGizmoAxis==0)o.x+=.25f;else if(s->activeGizmoAxis==1)o.y+=.25f;else o.z+=.25f;}
			nk_layout_row_dynamic(ctx,25,1);nk_label(ctx,"Components",NK_TEXT_LEFT);for(size_t ci=0;ci<o.components.size();++ci){if(ci>=o.componentExpanded.size())o.componentExpanded.push_back(true);nk_layout_row_dynamic(ctx,26,2);string shownName=isScriptComponent(o.components[ci])?scriptComponentName(o.components[ci]):o.components[ci];string componentButton=(o.componentExpanded[ci]?"v  ":">  ")+shownName;if(nk_button_label(ctx,componentButton.c_str()))o.componentExpanded[ci]=!o.componentExpanded[ci];if(nk_button_label(ctx,"Remove")){if(o.components[ci]=="MeshCollider")o.meshColliderTarget=-1;if(isScriptComponent(o.components[ci]))o.scriptFields.erase(remove_if(o.scriptFields.begin(),o.scriptFields.end(),[&](const ScriptField&field){return field.scriptPath==o.components[ci].substr(7);}),o.scriptFields.end());o.components.erase(o.components.begin()+ci);o.componentExpanded.erase(o.componentExpanded.begin()+ci);break;}
			if(!o.componentExpanded[ci])continue;const string&component=o.components[ci];if(component=="MeshCollider"){nk_layout_row_dynamic(ctx,24,1);string assigned=o.meshColliderTarget>=0&&o.meshColliderTarget<(int)s->scene.size()?s->scene[o.meshColliderTarget].name:"None";nk_label(ctx,("Assigned Mesh: "+assigned).c_str(),NK_TEXT_LEFT);nk_layout_row_dynamic(ctx,26,1);if(nk_button_label(ctx,"Assign")){s->assigningObject=s->selectedObject;s->assignColliderOpen=!s->assignColliderOpen;}if(s->assignColliderOpen){nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Select from Hierarchy",NK_TEXT_LEFT);for(size_t target=0;target<s->scene.size();++target){nk_layout_row_dynamic(ctx,25,1);if(nk_button_label(ctx,s->scene[target].name.c_str())){o.meshColliderTarget=(int)target;s->assignColliderOpen=false;}}}}
			else if(component=="BoxCollider"){nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Box collider follows object scale",NK_TEXT_LEFT);}
			else if(component=="SphereCollider"){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Radius",.01f,&o.colliderRadius,100,.05f,.05f);}
			else if(component=="CapsuleCollider"){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Radius",.01f,&o.colliderRadius,100,.05f,.05f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Height",.01f,&o.colliderHeight,100,.1f,.1f);}
			else if(component=="Light"){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Intensity",0,&o.lightIntensity,20,.1f,.1f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Range",.1f,&o.lightRange,500,.5f,.5f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Color R",0,&o.lightR,1,.05f,.05f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Color G",0,&o.lightG,1,.05f,.05f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Color B",0,&o.lightB,1,.05f,.05f);if(o.type=="Spot Light"){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Spot Angle",1,&o.spotAngle,179,1,1);}if(o.type=="Rectangle Light"){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Width",.1f,&o.lightWidth,100,.1f,.1f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Height",.1f,&o.lightHeight,100,.1f,.1f);}}
			else if(component=="Camera"){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Field of View",10,&o.cameraFov,120,1,1);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Near Clip",.01f,&o.cameraNear,100,.05f,.05f);nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,"Far Clip",max(o.cameraNear+.01f,1.0f),&o.cameraFar,100000,1,1);nk_layout_row_dynamic(ctx,26,1);if(nk_button_label(ctx,s->cameraViewObject==s->selectedObject?"Exit Camera View":"Use Camera View"))s->cameraViewObject=s->cameraViewObject==s->selectedObject?-1:s->selectedObject;}
			else if(isScriptComponent(component)){string scriptPath=component.substr(7);nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Function Update() runs each frame",NK_TEXT_LEFT);nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"TurnEntity Self, x, y, z",NK_TEXT_LEFT);for(size_t fi=0;fi<o.scriptFields.size();++fi)if(o.scriptFields[fi].scriptPath==scriptPath){ScriptField&field=o.scriptFields[fi];if(field.numeric){nk_layout_row_dynamic(ctx,24,1);nk_property_float(ctx,field.name.c_str(),-100000,&field.number,100000,.1f,.1f);sprintf_s(field.text,"%g",field.number);}else{nk_layout_row_begin(ctx,NK_DYNAMIC,25,2);nk_layout_row_push(ctx,.42f);nk_label(ctx,field.name.c_str(),NK_TEXT_LEFT);nk_layout_row_push(ctx,.58f);nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,field.text,sizeof(field.text),nk_filter_default);nk_layout_row_end(ctx);}}}
		}
		nk_layout_row_dynamic(ctx,28,1);if(nk_button_label(ctx,"+ Add Component")){s->addComponentOpen=!s->addComponentOpen;s->componentSearch[0]=0;}if(s->addComponentOpen){nk_layout_row_dynamic(ctx,24,1);nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,s->componentSearch,sizeof(s->componentSearch),nk_filter_default);nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Components",NK_TEXT_LEFT);const char *components[]={"BoxCollider","SphereCollider","CapsuleCollider","MeshCollider","MeshRenderer","Light","Camera"};for(int ci=0;ci<7;++ci)if(containsInsensitive(components[ci],s->componentSearch)){nk_layout_row_dynamic(ctx,25,1);if(nk_button_label(ctx,components[ci])){addSceneComponent(o,components[ci],s->selectedObject);s->addComponentOpen=false;}}refreshProjectScripts(s);if(!s->projectScripts.empty()){nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Project BB scripts",NK_TEXT_LEFT);}for(size_t si=0;si<s->projectScripts.size();++si)if(containsInsensitive(s->projectScripts[si],s->componentSearch)){nk_layout_row_dynamic(ctx,25,1);string label=scriptComponentName("Script:"+s->projectScripts[si]);if(nk_button_label(ctx,label.c_str())){string component="Script:"+s->projectScripts[si];addSceneComponent(o,component,s->selectedObject);loadScriptFields(o,s->projectRoot,s->projectScripts[si]);s->addComponentOpen=false;}}}
		}else{nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Select an object",NK_TEXT_LEFT);}}nk_group_end(ctx);
	if(s->hierarchyContextOpen&&s->hierarchyContextTarget>=0&&s->hierarchyContextTarget<(int)s->scene.size()){if(nk_popup_begin(ctx,NK_POPUP_STATIC,"Hierarchy Item",NK_WINDOW_BORDER|NK_WINDOW_TITLE,nk_rect(s->hierarchyMenuX,s->hierarchyMenuY,244,154))){nk_layout_row_dynamic(ctx,38,1);if(nk_button_label(ctx,"Rename")){strncpy_s(s->hierarchyRename,s->scene[s->hierarchyContextTarget].name.c_str(),_TRUNCATE);s->hierarchyRenameOpen=true;s->hierarchyContextOpen=false;nk_popup_close(ctx);}nk_layout_row_dynamic(ctx,38,1);if(nk_button_label(ctx,"Delete")){deleteSceneObject(s,s->hierarchyContextTarget);s->hierarchyContextOpen=false;nk_popup_close(ctx);}nk_popup_end(ctx);}else s->hierarchyContextOpen=false;}
	if(s->hierarchyRenameOpen){if(nk_popup_begin(ctx,NK_POPUP_STATIC,"Rename Object",NK_WINDOW_BORDER|NK_WINDOW_TITLE,nk_rect(s->hierarchyMenuX,s->hierarchyMenuY,250,120))){nk_layout_row_dynamic(ctx,30,1);nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,s->hierarchyRename,sizeof(s->hierarchyRename),nk_filter_default);nk_layout_row_dynamic(ctx,30,2);if(nk_button_label(ctx,"Apply")){if(s->hierarchyContextTarget>=0&&s->hierarchyContextTarget<(int)s->scene.size()&&s->hierarchyRename[0])s->scene[s->hierarchyContextTarget].name=s->hierarchyRename;s->hierarchyRenameOpen=false;nk_popup_close(ctx);}if(nk_button_label(ctx,"Cancel")){s->hierarchyRenameOpen=false;nk_popup_close(ctx);}nk_popup_end(ctx);}else s->hierarchyRenameOpen=false;}
	nk_layout_row_end(ctx);
}

static void loadEditor(SurfaceState *s);

static void command(SurfaceState *s,UINT id){
	if(id==ID_ABOUT){s->aboutOpen=true;return;}
	if(id==ID_BLITZIDE_SETTINGS){s->optionAssociation=prefs.registerBBFileAssociation;s->optionDirectSave=prefs.saveDirectToBB;s->optionProfiling=prefs.debuggerProfilingEnabled;s->optionNavigatorIcons=prefs.navigatorUseIcons;s->optionBackups=prefs.edit_backup;s->settingsError.clear();s->settingsOpen=true;return;}
	if(id==ID_CHANGE_RENDERER){s->rendererDX12=nk_true;s->rendererOpen=true;return;}
	if(id==ID_COMMANDLINE){strncpy_s(s->commandLineText,sizeof(s->commandLineText),prefs.cmd_line.c_str(),_TRUNCATE);s->commandLineOpen=true;return;}
	if(id==ID_FIND||id==ID_REPLACE){strncpy_s(s->findText,sizeof(s->findText),s->frame->nuklearFindText().c_str(),_TRUNCATE);strncpy_s(s->replaceText,sizeof(s->replaceText),s->frame->nuklearReplaceText().c_str(),_TRUNCATE);s->findReplaceMode=id==ID_REPLACE;s->findStatus.clear();s->findOpen=true;return;}
	if(id==ID_DEVELOPER_ACCESS){memset(s->developerPassword,0,sizeof(s->developerPassword));s->developerError.clear();s->developerStatus.clear();s->developerAuthenticated=false;s->developerOpen=true;return;}
	if(s->context&&s->frame->nuklearCurrentIsEditor()) s->frame->nuklearSetSelection(s->context->text_edit.cursor,s->context->text_edit.select_start,s->context->text_edit.select_end);
	s->reloadEditorNextFrame=true;
	s->frame->PostMessage(WM_COMMAND,id,0);
}

static float textWidth(const struct nk_user_font *font,const char *text,int length){
	return font->width(font->userdata,font->height,text,length);
}

static void drawSyntaxLine(SurfaceState *s,const struct nk_rect &clip,float x,float y,const char *line,int length){
	struct nk_context *ctx=s->context;
	const struct nk_user_font *font=ctx->style.font;
	struct nk_color transparent=nk_rgba(0,0,0,0);
	for(int i=0;i<length;){
		int start=i,end=i+1;nk_color color=nk_rgb(222,228,237);
		unsigned char c=(unsigned char)line[i];
		if(c==';'){end=length;color=nk_rgb(163,190,140);}
		else if(c=='"') {while(end<length){if(line[end++]=='"')break;}color=nk_rgb(235,203,139);}
		else if(c=='$'&&i+1<length&&isxdigit((unsigned char)line[i+1])){while(end<length&&isxdigit((unsigned char)line[end]))++end;color=nk_rgb(180,142,173);}
		else if(isdigit(c)){while(end<length&&isdigit((unsigned char)line[end]))++end;color=nk_rgb(180,142,173);}
		else if(isalpha(c)||c=='_'){
			while(end<length&&(isalnum((unsigned char)line[end])||line[end]=='_'))++end;
			if(Editor::isKeyword(string(line+i,end-i)))color=nk_rgb(136,192,208);
		}
		string token(line+i,end-i);
		float w=max(1.0f,textWidth(font,token.c_str(),(int)token.size()));
		struct nk_rect r=nk_rect(x,y,w+1,font->height+2);
		if(r.x+r.w>=clip.x&&r.x<=clip.x+clip.w&&r.y+r.h>=clip.y&&r.y<=clip.y+clip.h)
			nk_draw_text(nk_window_get_canvas(ctx),r,token.c_str(),(int)token.size(),font,transparent,color);
		x+=w;i=end;
	}
}

static void drawPanels(SurfaceState *s){
	struct nk_context *ctx=s->context;
	if(s->aboutOpen){
		float w=560,h=330;
		if(nk_begin_titled(ctx,"about-blitzdx","About BlitzDX",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR|NK_WINDOW_CLOSABLE)){
			nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"BlitzDX - Release Version",NK_TEXT_LEFT);
			nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Programming and design (BlitzDX): Safeswing/Unityzz",NK_TEXT_LEFT);
			nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Programming and design (Blitz3D): Mark Sibly (Rest in peace)",NK_TEXT_LEFT);
			nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Keeping this project alive: juanjpro",NK_TEXT_LEFT);
			nk_layout_row_dynamic(ctx,38,1);nk_label_wrap(ctx,"Documentation: Mark Sibly, Simon Harrison, Paul Gerfen, Shane Monroe and the Blitz Doc Team (Blitz3D)");
			nk_layout_row_dynamic(ctx,38,1);nk_label_wrap(ctx,"Testing and support: James Boyd, Simon Armstrong and the Blitz Dev Team (Blitz3D)");
			nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Image loader courtesy of FreeImage by Floris van den berg",NK_TEXT_LEFT);
			nk_layout_row_dynamic(ctx,28,1);if(nk_button_label(ctx,"Close"))s->aboutOpen=false;
		}else s->aboutOpen=false;
		nk_end(ctx);
	}
	if(s->settingsOpen){
		float w=480,h=390;
		if(nk_begin_titled(ctx,"blitzide-settings","BlitzDX IDE Settings",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR|NK_WINDOW_CLOSABLE)){
			nk_layout_row_dynamic(ctx,22,1);
#ifdef _WIN64
			nk_label(ctx,"Architecture: x64 (Always)",NK_TEXT_LEFT);
#else
			nk_label(ctx,"Architecture: x86",NK_TEXT_LEFT);
#endif
			nk_layout_row_dynamic(ctx,26,1);nk_checkbox_label(ctx,"Associate .bb files with BlitzDX",&s->optionAssociation);
			nk_layout_row_dynamic(ctx,26,1);nk_checkbox_label(ctx,"Save directly to .bb files",&s->optionDirectSave);
			nk_layout_row_dynamic(ctx,26,1);nk_checkbox_label(ctx,"Enable GPU/CPU profiling",&s->optionProfiling);
			nk_layout_row_dynamic(ctx,26,1);nk_checkbox_label(ctx,"Use icons in the navigator",&s->optionNavigatorIcons);
			nk_layout_row_dynamic(ctx,28,1);nk_property_int(ctx,"Backup copies",0,&s->optionBackups,99,1,1.0f);
			if(!s->settingsError.empty()){nk_layout_row_dynamic(ctx,42,1);nk_label_wrap(ctx,s->settingsError.c_str());}
			nk_layout_row_dynamic(ctx,30,2);
			if(nk_button_label(ctx,"Apply and Save")){
				if(s->frame->applyNuklearIDEOptions(s->optionAssociation!=0,s->optionDirectSave!=0,s->optionProfiling!=0,s->optionNavigatorIcons!=0,s->optionBackups,s->settingsError))s->settingsOpen=false;
			}
			if(nk_button_label(ctx,"Cancel")){s->settingsOpen=false;s->settingsError.clear();}
		}else{s->settingsOpen=false;s->settingsError.clear();}
		nk_end(ctx);
	}
	if(s->rendererOpen){
		float w=430,h=240;
		if(nk_begin_titled(ctx,"renderer-settings","Graphics Renderer",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR|NK_WINDOW_CLOSABLE)){
			nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Choose the preferred Graphics3D renderer.",NK_TEXT_LEFT);
			s->rendererDX12=nk_true;
			nk_layout_row_begin(ctx,NK_DYNAMIC,30,2);nk_layout_row_push(ctx,0.5f);if(nk_option_label(ctx,"DirectX 12",nk_true))s->rendererDX12=nk_true;
			nk_layout_row_push(ctx,0.5f);struct nk_rect dx7Bounds=nk_widget_bounds(ctx);nk_widget_disable_begin(ctx);nk_option_label(ctx,"Legacy DirectX 7",nk_false);nk_widget_disable_end(ctx);nk_layout_row_end(ctx);
			if(nk_input_is_mouse_hovering_rect(&ctx->input,dx7Bounds))nk_tooltip(ctx,"DirectX 7 Is unsupported as of now.");
			nk_layout_row_dynamic(ctx,38,1);nk_label_wrap(ctx,"DirectX 12 is the supported renderer. DirectX 7 is disabled.");
			nk_layout_row_dynamic(ctx,30,2);if(nk_button_label(ctx,"Apply")){s->frame->nuklearApplyRenderer("directx12");s->rendererOpen=false;}if(nk_button_label(ctx,"Cancel"))s->rendererOpen=false;
		}else s->rendererOpen=false;
		nk_end(ctx);
	}
	if(s->commandLineOpen){
		float w=500,h=190;
		if(nk_begin_titled(ctx,"program-command-line","Program Command Line",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR|NK_WINDOW_CLOSABLE)){
			nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Arguments passed to the program when you run it:",NK_TEXT_LEFT);
			nk_layout_row_dynamic(ctx,34,1);nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,s->commandLineText,sizeof(s->commandLineText),nk_filter_default);
			nk_layout_row_dynamic(ctx,32,2);if(nk_button_label(ctx,"Save")){s->frame->nuklearApplyCommandLine(s->commandLineText);s->commandLineOpen=false;}if(nk_button_label(ctx,"Cancel"))s->commandLineOpen=false;
		}else s->commandLineOpen=false;
		nk_end(ctx);
	}
	if(s->findOpen){
		float w=500,h=s->findReplaceMode?330:290;
		if(nk_begin_titled(ctx,"find-replace","Find and Replace",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR|NK_WINDOW_CLOSABLE)){
			nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Find",NK_TEXT_LEFT);
			nk_layout_row_dynamic(ctx,32,1);nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,s->findText,sizeof(s->findText),nk_filter_default);
			if(s->findReplaceMode){nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,"Replace with",NK_TEXT_LEFT);nk_layout_row_dynamic(ctx,32,1);nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,s->replaceText,sizeof(s->replaceText),nk_filter_default);}
			nk_layout_row_dynamic(ctx,26,2);nk_checkbox_label(ctx,"Match case",&s->findMatchCase);nk_checkbox_label(ctx,"Whole word",&s->findWholeWord);
			nk_layout_row_dynamic(ctx,26,1);nk_checkbox_label(ctx,"Select match in editor",&s->findPointCursor);
			if(!s->findStatus.empty()){nk_layout_row_dynamic(ctx,22,1);nk_label(ctx,s->findStatus.c_str(),NK_TEXT_LEFT);}
			nk_layout_row_dynamic(ctx,32,2);
			if(s->findReplaceMode&&nk_button_label(ctx,"Replace Next")){if(s->frame->nuklearPerformReplace(s->findText,s->replaceText,s->findMatchCase!=0,s->findWholeWord!=0,s->findPointCursor!=0)){s->reloadEditorNextFrame=true;s->findStatus="Match replaced";}else s->findStatus="No more matching text";}
			if(nk_button_label(ctx,"Find Next")){if(s->frame->nuklearPerformFind(s->findText,s->findMatchCase!=0,s->findWholeWord!=0,s->findPointCursor!=0)){s->reloadEditorNextFrame=true;s->findStatus.clear();}else s->findStatus="No matching text found";}
			nk_layout_row_dynamic(ctx,28,1);if(nk_button_label(ctx,"Close"))s->findOpen=false;
		}else s->findOpen=false;
		nk_end(ctx);
	}
	if(s->developerOpen){
		float w=500,h=s->developerAuthenticated?350:240;
		if(nk_begin_titled(ctx,"developer-access",s->developerAuthenticated?"Developer Tools":"Developer Access",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR|NK_WINDOW_CLOSABLE)){
			if(!s->developerAuthenticated){
				nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Enter the developer access code.",NK_TEXT_LEFT);
				nk_layout_row_dynamic(ctx,34,1);struct nk_rect passwordRect=nk_widget_bounds(ctx);struct nk_style_edit editStyle=ctx->style.edit;
				ctx->style.edit.text_normal=ctx->style.edit.text_hover=ctx->style.edit.text_active=nk_rgba(0,0,0,0);ctx->style.edit.selected_text_normal=ctx->style.edit.selected_text_hover=nk_rgba(0,0,0,0);ctx->style.edit.cursor_normal=ctx->style.edit.cursor_hover=nk_rgba(0,0,0,0);
				nk_edit_string_zero_terminated(ctx,NK_EDIT_FIELD,s->developerPassword,sizeof(s->developerPassword),nk_filter_default);ctx->style.edit=editStyle;
				string mask(strlen(s->developerPassword),'*');const struct nk_user_font *font=ctx->style.font;struct nk_rect maskRect=nk_rect(passwordRect.x+editStyle.padding.x+editStyle.border,passwordRect.y+editStyle.padding.y+editStyle.border,(float)passwordRect.w,font->height+2);
				nk_draw_text(nk_window_get_canvas(ctx),maskRect,mask.c_str(),(int)mask.size(),font,nk_rgba(0,0,0,0),nk_rgb(220,226,235));
				if(!s->developerError.empty()){nk_layout_row_dynamic(ctx,36,1);nk_label_wrap(ctx,s->developerError.c_str());}
				nk_layout_row_dynamic(ctx,32,2);if(nk_button_label(ctx,"Unlock")){if(s->frame->nuklearDeveloperLogin(s->developerPassword,s->developerError)){s->developerAuthenticated=true;s->developerError.clear();}else memset(s->developerPassword,0,sizeof(s->developerPassword));}if(nk_button_label(ctx,"Cancel"))s->developerOpen=false;
			}else{
				nk_layout_row_dynamic(ctx,28,2);
				if(nk_button_label(ctx,"Halloween greeting"))s->developerStatus="Happy Halloween to everyone!";
				if(nk_button_label(ctx,"Christmas greeting"))s->developerStatus="Merry Christmas everyone!";
				if(nk_button_label(ctx,"Developer birthday"))s->developerStatus="This day is the lead developer's birthday.";
				if(nk_button_label(ctx,"Monthly memory check"))s->developerStatus="Achievement for a month without a memory access violation.";
				if(nk_button_label(ctx,"Mark Sibly birthday"))s->developerStatus="Happy birthday to Mark Sibly.";
				if(!s->developerStatus.empty()){nk_layout_row_dynamic(ctx,40,1);nk_label_wrap(ctx,s->developerStatus.c_str());}
				nk_layout_row_dynamic(ctx,30,1);if(nk_button_label(ctx,"Close"))s->developerOpen=false;
			}
		}else s->developerOpen=false;
		nk_end(ctx);
	}
	if(s->alertOpen){
		float w=560,h=260;
		if(nk_begin_titled(ctx,"nuklear-alert",s->frame->nuklearAlertTitle().c_str(),nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR|NK_WINDOW_CLOSABLE)){
			nk_layout_row_dynamic(ctx,145,1);nk_label_wrap(ctx,s->frame->nuklearAlertMessage().c_str());
			nk_layout_row_dynamic(ctx,34,1);if(nk_button_label(ctx,"OK")){s->frame->clearNuklearAlert();s->alertOpen=false;}
		}else{s->frame->clearNuklearAlert();s->alertOpen=false;}
		nk_end(ctx);
	}
	if(s->frame->nuklearCloseConfirmationPending()){
		float w=500,h=210;
		if(nk_begin_titled(ctx,"close-confirmation","Unsaved Changes",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR)){
			nk_layout_row_dynamic(ctx,70,1);nk_label_wrap(ctx,s->frame->nuklearCloseConfirmationText().c_str());
			nk_layout_row_dynamic(ctx,34,3);
			if(nk_button_label(ctx,"Save"))PostMessage(s->frame->GetSafeHwnd(),WM_NUKLEAR_CLOSE_RESPONSE,1,0);
			if(nk_button_label(ctx,"Discard"))PostMessage(s->frame->GetSafeHwnd(),WM_NUKLEAR_CLOSE_RESPONSE,2,0);
			if(nk_button_label(ctx,"Cancel"))PostMessage(s->frame->GetSafeHwnd(),WM_NUKLEAR_CLOSE_RESPONSE,0,0);
		}
		nk_end(ctx);
	}
	if(s->frame->nuklearPublishConfirmationPending()){
		float w=500,h=220;
		if(nk_begin_titled(ctx,"publish-confirmation","Create Executable",nk_rect((s->width-w)*.5f,(s->height-h)*.5f,w,h),NK_WINDOW_BORDER|NK_WINDOW_TITLE|NK_WINDOW_NO_SCROLLBAR)){
			nk_layout_row_dynamic(ctx,80,1);nk_label_wrap(ctx,"Debugging is enabled. Published executables will run more slowly. Continue anyway?");
			nk_layout_row_dynamic(ctx,34,2);if(nk_button_label(ctx,"Continue"))PostMessage(s->frame->GetSafeHwnd(),WM_NUKLEAR_PUBLISH_RESPONSE,1,0);if(nk_button_label(ctx,"Cancel"))PostMessage(s->frame->GetSafeHwnd(),WM_NUKLEAR_PUBLISH_RESPONSE,0,0);
		}
		nk_end(ctx);
	}
}

static bool initialize(SurfaceState *s,HWND hwnd){
	RECT rect;GetClientRect(hwnd,&rect);s->width=rect.right;s->height=rect.bottom;
	if(FAILED(D3D12CreateDevice(0,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&s->device)))) return false;
	D3D12_COMMAND_QUEUE_DESC queueDesc={};queueDesc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
	if(FAILED(s->device->CreateCommandQueue(&queueDesc,IID_PPV_ARGS(&s->queue)))) return false;
	ComPtr<IDXGIFactory4> factory;
	if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
	DXGI_SWAP_CHAIN_DESC1 desc={};desc.Width=s->width;desc.Height=s->height;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=FrameCount;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
	ComPtr<IDXGISwapChain1> chain;
	if(FAILED(factory->CreateSwapChainForHwnd(s->queue.Get(),hwnd,&desc,0,0,&chain))) return false;
	if(FAILED(chain.As(&s->swapChain))) return false;
	D3D12_DESCRIPTOR_HEAP_DESC heapDesc={};heapDesc.NumDescriptors=FrameCount;heapDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	if(FAILED(s->device->CreateDescriptorHeap(&heapDesc,IID_PPV_ARGS(&s->rtvHeap)))) return false;
	s->rtvStride=s->device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
	D3D12_CPU_DESCRIPTOR_HANDLE rtv=s->rtvHeap->GetCPUDescriptorHandleForHeapStart();
	for(UINT i=0;i<FrameCount;++i){
		if(FAILED(s->swapChain->GetBuffer(i,IID_PPV_ARGS(&s->targets[i])))) return false;
		s->device->CreateRenderTargetView(s->targets[i].Get(),0,rtv);rtv.ptr+=s->rtvStride;
		if(FAILED(s->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&s->allocators[i])))) return false;
	}
	if(FAILED(s->device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,s->allocators[0].Get(),0,IID_PPV_ARGS(&s->commandList)))) return false;
	s->commandList->Close();
	if(FAILED(s->device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&s->fence)))) return false;
	s->fenceEvent=CreateEvent(0,FALSE,FALSE,0);if(!s->fenceEvent) return false;
	s->context=nk_d3d12_init(s->device.Get(),s->width,s->height,4*1024*1024,1*1024*1024,0);if(!s->context) return false;
	struct nk_color theme[NK_COLOR_COUNT];
	theme[NK_COLOR_TEXT]=nk_rgb(220,226,235);theme[NK_COLOR_WINDOW]=nk_rgb(30,34,42);theme[NK_COLOR_HEADER]=nk_rgb(37,43,53);theme[NK_COLOR_BORDER]=nk_rgb(55,64,78);
	theme[NK_COLOR_BUTTON]=nk_rgb(43,49,60);theme[NK_COLOR_BUTTON_HOVER]=nk_rgb(58,70,88);theme[NK_COLOR_BUTTON_ACTIVE]=nk_rgb(74,98,128);
	theme[NK_COLOR_TOGGLE]=nk_rgb(38,44,54);theme[NK_COLOR_TOGGLE_HOVER]=nk_rgb(58,70,88);theme[NK_COLOR_TOGGLE_CURSOR]=nk_rgb(136,192,208);
	theme[NK_COLOR_SELECT]=nk_rgb(43,49,60);theme[NK_COLOR_SELECT_ACTIVE]=nk_rgb(58,70,88);theme[NK_COLOR_SLIDER]=nk_rgb(43,49,60);theme[NK_COLOR_SLIDER_CURSOR]=nk_rgb(94,129,172);theme[NK_COLOR_SLIDER_CURSOR_HOVER]=nk_rgb(129,161,193);theme[NK_COLOR_SLIDER_CURSOR_ACTIVE]=nk_rgb(136,192,208);
	theme[NK_COLOR_PROPERTY]=nk_rgb(37,43,53);theme[NK_COLOR_EDIT]=nk_rgb(26,30,37);theme[NK_COLOR_EDIT_CURSOR]=nk_rgb(136,192,208);theme[NK_COLOR_COMBO]=nk_rgb(37,43,53);
	theme[NK_COLOR_CHART]=nk_rgb(37,43,53);theme[NK_COLOR_CHART_COLOR]=nk_rgb(136,192,208);theme[NK_COLOR_CHART_COLOR_HIGHLIGHT]=nk_rgb(163,190,140);theme[NK_COLOR_SCROLLBAR]=nk_rgb(30,34,42);
	theme[NK_COLOR_SCROLLBAR_CURSOR]=nk_rgb(67,78,95);theme[NK_COLOR_SCROLLBAR_CURSOR_HOVER]=nk_rgb(94,129,172);theme[NK_COLOR_SCROLLBAR_CURSOR_ACTIVE]=nk_rgb(136,192,208);theme[NK_COLOR_TAB_HEADER]=nk_rgb(37,43,53);
	theme[NK_COLOR_KNOB]=nk_rgb(43,49,60);theme[NK_COLOR_KNOB_CURSOR]=nk_rgb(94,129,172);theme[NK_COLOR_KNOB_CURSOR_HOVER]=nk_rgb(129,161,193);theme[NK_COLOR_KNOB_CURSOR_ACTIVE]=nk_rgb(136,192,208);
	nk_style_from_table(s->context,theme);
	s->context->style.button.rounding=6;s->context->style.button.border=0;s->context->style.button.padding=nk_vec2(8,5);
	s->context->style.menu_button.rounding=4;s->context->style.menu_button.padding=nk_vec2(8,4);
	s->context->style.window.rounding=8;s->context->style.window.border=1;s->context->style.window.spacing=nk_vec2(8,6);
	s->context->style.edit.rounding=6;s->context->style.edit.padding=nk_vec2(8,6);s->context->style.edit.row_padding=3;
	struct nk_font_atlas *atlas=0;nk_d3d12_font_stash_begin(&atlas);
	WCHAR exe[MAX_PATH];GetWindowsDirectoryW(exe,MAX_PATH);wcscat_s(exe,MAX_PATH,L"\\Fonts\\CascadiaCode.ttf");
	if(GetFileAttributesW(exe)==INVALID_FILE_ATTRIBUTES){GetModuleFileNameW(0,exe,MAX_PATH);WCHAR *slash=wcsrchr(exe,L'\\');if(slash) *(slash+1)=0;wcscat_s(exe,MAX_PATH,L"fonts\\JetBrainsMono-Regular.ttf");}
	char fontPath[MAX_PATH];WideCharToMultiByte(CP_ACP,0,exe,-1,fontPath,MAX_PATH,0,0);
	struct nk_font *font=nk_font_atlas_add_from_file(atlas,fontPath,15,0);if(font) nk_style_set_font(s->context,&font->handle);
	if(FAILED(s->allocators[0]->Reset())||FAILED(s->commandList->Reset(s->allocators[0].Get(),0))) return false;
	nk_d3d12_font_stash_end(s->commandList.Get());
	if(FAILED(s->commandList->Close())) return false;
	ID3D12CommandList *lists[]={s->commandList.Get()};s->queue->ExecuteCommandLists(1,lists);
	s->fenceValues[0]=++s->nextFenceValue;
	if(FAILED(s->queue->Signal(s->fence.Get(),s->fenceValues[0]))) return false;
	s->initialized=true;
	nk_input_begin(s->context);
	return true;
}

static void waitFrame(SurfaceState *s,UINT index){
	UINT64 value=s->fenceValues[index];if(value&&s->fence->GetCompletedValue()<value){s->fence->SetEventOnCompletion(value,s->fenceEvent);WaitForSingleObject(s->fenceEvent,INFINITE);}
}

static bool waitForGPU(SurfaceState *s){
	if(!s||!s->queue||!s->fence||!s->fenceEvent) return false;
	UINT64 value=s->nextFenceValue;
	if(!value){
		value=++s->nextFenceValue;
		if(FAILED(s->queue->Signal(s->fence.Get(),value))) return false;
	}
	if(s->fence->GetCompletedValue()>=value) return true;
	if(FAILED(s->fence->SetEventOnCompletion(value,s->fenceEvent))) return false;
	return WaitForSingleObject(s->fenceEvent,INFINITE)==WAIT_OBJECT_0;
}

static bool createSurfaceTargets(SurfaceState *s){
	D3D12_CPU_DESCRIPTOR_HANDLE handle=s->rtvHeap->GetCPUDescriptorHandleForHeapStart();
	for(UINT i=0;i<FrameCount;++i){
		if(FAILED(s->swapChain->GetBuffer(i,IID_PPV_ARGS(&s->targets[i])))){
			for(UINT release=0;release<FrameCount;++release) s->targets[release].Reset();
			return false;
		}
		s->device->CreateRenderTargetView(s->targets[i].Get(),0,handle);
		handle.ptr+=s->rtvStride;
	}
	return true;
}

static bool resizeSurface(SurfaceState *s,int width,int height){
	if(!s||!s->swapChain||width<=0||height<=0) return false;
	if(width==s->width&&height==s->height) return true;
	if(!waitForGPU(s)) return false;
	// The closed command list retains references to the last swap-chain buffers.
	// Reset it after the GPU fence completes so ResizeBuffers can release them.
	UINT index=s->swapChain->GetCurrentBackBufferIndex();
	if(index>=FrameCount||FAILED(s->allocators[index]->Reset())||FAILED(s->commandList->Reset(s->allocators[index].Get(),0))||FAILED(s->commandList->Close())){
		OutputDebugStringA("BlitzDX IDE: Could not reset the Nuklear command list before resizing.\n");
		return false;
	}
	for(UINT i=0;i<FrameCount;++i) s->targets[i].Reset();
	HRESULT result=s->swapChain->ResizeBuffers(FrameCount,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,0);
	if(FAILED(result)){
		DXGI_SWAP_CHAIN_DESC1 desc={};
		if(SUCCEEDED(s->swapChain->GetDesc1(&desc))){
			s->width=(int)desc.Width;s->height=(int)desc.Height;
			if(createSurfaceTargets(s)) nk_d3d12_resize(s->width,s->height);
		}
		char message[128];sprintf_s(message,"BlitzDX IDE: Nuklear swap-chain resize failed (0x%08lX).\n",(unsigned long)result);OutputDebugStringA(message);
		return false;
	}
	s->width=width;s->height=height;
	if(!createSurfaceTargets(s)){
		OutputDebugStringA("BlitzDX IDE: Could not reacquire Nuklear swap-chain buffers after resize.\n");
		return false;
	}
	nk_d3d12_resize(width,height);
	return true;
}

static void loadEditor(SurfaceState *s){
	s->activeTab=s->frame->nuklearCurrentTab();
	s->focusEditor=s->activeTab>=0;
	string contents=s->frame->nuklearCurrentText();
	s->lastSyncedText=contents;
	s->textLength=min((int)contents.size(),TextLimit);if(s->textLength) memcpy(s->text.data(),contents.data(),s->textLength);s->text[s->textLength]=0;
	if(s->context){int cursor=min(s->frame->nuklearTextCursor(),s->textLength),selectionStart=0,selectionEnd=0;s->frame->nuklearTextSelection(selectionStart,selectionEnd);s->context->text_edit.cursor=cursor;s->context->text_edit.select_start=min(selectionStart,s->textLength);s->context->text_edit.select_end=min(selectionEnd,s->textLength);s->context->text_edit.scrollbar.y=0;}
}

static bool menu(SurfaceState *s,const char *title,const MenuItem *items,int count){
	struct nk_context *ctx=s->context;
	bool open=nk_menu_begin_label(ctx,title,NK_TEXT_LEFT,nk_vec2(190,(float)min(count*25+12,max(60,s->height-55))));
	if(open){
		for(int i=0;i<count;++i){
			nk_layout_row_dynamic(ctx,23,1);
			if(items[i].id==0) nk_rule_horizontal(ctx,nk_rgb(65,71,82),false);
			else if(nk_menu_item_label(ctx,items[i].label,NK_TEXT_LEFT)) command(s,items[i].id);
		}
		nk_menu_end(ctx);
	}
	return open;
}

static void drawConsoleWarningIcon(struct nk_command_buffer *canvas,float x,float y,bool warning){
	struct nk_color color=warning?nk_rgb(210,153,34):nk_rgb(248,81,73);
	nk_fill_circle(canvas,nk_rect(x,y,14,14),color);
	nk_stroke_line(canvas,x+7,y+3,x+7,y+8,1.6f,nk_rgb(31,35,42));
	nk_fill_circle(canvas,nk_rect(x+6,y+10,2,2),nk_rgb(31,35,42));
}

struct ProjectEntry{string name,path;bool directory;};
static string parentFolder(const string&path){size_t slash=path.find_last_of("\\/");if(slash==string::npos)return path;if(slash==2&&path.size()>2&&path[1]==':')return path.substr(0,3);if(slash==0)return path.substr(0,1);return path.substr(0,slash);}
static string uniqueProjectPath(const string&root,const string&base,const string&extension,bool directory){for(int i=1;i<10000;++i){string name=i==1?base:base+" "+std::to_string(i);if(!extension.empty())name+=extension;string path=pathJoin(root,name);if(GetFileAttributesA(path.c_str())==INVALID_FILE_ATTRIBUTES){if(directory){if(CreateDirectoryA(path.c_str(),0))return path;}else{ofstream out(path.c_str(),ios::binary);if(out)return path;}}}return string();}
static void drawProjectBrowser(SurfaceState*s,struct nk_context*ctx){refreshProjectScripts(s);nk_layout_row_dynamic(ctx,20,1);string projectLocation="Project: "+s->projectRoot+"   Folder: "+s->projectBrowsePath;nk_label(ctx,projectLocation.c_str(),NK_TEXT_LEFT);string parent=parentFolder(s->projectBrowsePath);nk_layout_row_dynamic(ctx,23,1);if(parent!=s->projectBrowsePath&&nk_button_label(ctx,"..  Parent Folder"))s->projectBrowsePath=parent;vector<ProjectEntry> entries;string pattern=pathJoin(s->projectBrowsePath,"*");WIN32_FIND_DATAA data;HANDLE h=FindFirstFileA(pattern.c_str(),&data);if(h!=INVALID_HANDLE_VALUE){do{if(!strcmp(data.cFileName,".")||!strcmp(data.cFileName,".."))continue;ProjectEntry entry;entry.name=data.cFileName;entry.path=pathJoin(s->projectBrowsePath,entry.name);entry.directory=(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;entries.push_back(entry);}while(FindNextFileA(h,&data));FindClose(h);}sort(entries.begin(),entries.end(),[](const ProjectEntry&a,const ProjectEntry&b){if(a.directory!=b.directory)return a.directory>b.directory;return _stricmp(a.name.c_str(),b.name.c_str())<0;});for(size_t i=0;i<entries.size();++i){nk_layout_row_dynamic(ctx,24,1);struct nk_rect row=nk_widget_bounds(ctx);string label=(entries[i].directory?"[Folder]  ":"[File]  ")+entries[i].name;if(nk_button_label(ctx,label.c_str())){if(entries[i].directory)s->projectBrowsePath=entries[i].path;else{size_t dot=entries[i].name.find_last_of('.');if(dot!=string::npos&&_stricmp(entries[i].name.c_str()+dot,".bb")==0)s->frame->openNuklearProjectFile(entries[i].path);}}if(nk_input_is_mouse_pressed(&ctx->input,NK_BUTTON_RIGHT)&&nk_input_is_mouse_hovering_rect(&ctx->input,row)){s->projectContextOpen=true;s->projectMenuX=ctx->input.mouse.pos.x;s->projectMenuY=ctx->input.mouse.pos.y;}}
	struct nk_rect bounds=nk_window_get_bounds(ctx);if(nk_input_is_mouse_pressed(&ctx->input,NK_BUTTON_RIGHT)&&nk_input_is_mouse_hovering_rect(&ctx->input,bounds)){s->projectContextOpen=true;s->projectMenuX=ctx->input.mouse.pos.x;s->projectMenuY=ctx->input.mouse.pos.y;}if(s->projectContextOpen){float x=min(s->projectMenuX,max(0.0f,(float)s->width-270)),y=min(s->projectMenuY,max(0.0f,(float)s->height-175));if(nk_popup_begin(ctx,NK_POPUP_STATIC,"Project",NK_WINDOW_BORDER|NK_WINDOW_TITLE,nk_rect(x,y,260,170))){nk_layout_row_dynamic(ctx,28,1);if(s->projectBrowsePath!=s->projectRoot&&nk_button_label(ctx,"Set This as Project Root")){s->projectRoot=s->projectBrowsePath;s->projectScriptsDirty=true;s->projectContextOpen=false;nk_popup_close(ctx);}nk_layout_row_dynamic(ctx,28,1);if(nk_button_label(ctx,"Refresh Project")){s->projectScriptsDirty=true;refreshProjectScripts(s);}nk_layout_row_dynamic(ctx,34,1);if(nk_button_label(ctx,"Create Empty Folder")){uniqueProjectPath(s->projectBrowsePath,"New Folder","",true);s->projectContextOpen=false;nk_popup_close(ctx);}nk_layout_row_dynamic(ctx,34,1);if(nk_button_label(ctx,"Create > Empty BB Script")){string path=uniqueProjectPath(s->projectBrowsePath,"NewScript",".bb",false);s->projectContextOpen=false;nk_popup_close(ctx);if(!path.empty()){s->projectScriptsDirty=true;s->frame->openNuklearProjectFile(path);}}nk_popup_end(ctx);}else s->projectContextOpen=false;}}

static void drawConsole(SurfaceState *s,int height){
	struct nk_context *ctx=s->context;
	nk_layout_row_dynamic(ctx,height,1);
	struct nk_rect panelBounds=nk_widget_bounds(ctx);
	nk_fill_rect(nk_window_get_canvas(ctx),panelBounds,8,nk_rgb(24,28,35));
	nk_stroke_rect(nk_window_get_canvas(ctx),panelBounds,8,1,nk_rgb(56,67,82));
	if(nk_group_begin(ctx,"console-output",NK_WINDOW_BORDER)){
		nk_layout_row_begin(ctx,NK_DYNAMIC,26,4);nk_layout_row_push(ctx,.10f);if(nk_option_label(ctx,"CONSOLE",!s->projectTabActive))s->projectTabActive=false;nk_layout_row_push(ctx,.10f);if(nk_option_label(ctx,"PROJECT",s->projectTabActive))s->projectTabActive=true;nk_layout_row_push(ctx,.72f);string status=s->frame->nuklearStatus();nk_label(ctx,s->projectTabActive?s->projectBrowsePath.c_str():status.c_str(),NK_TEXT_LEFT);nk_layout_row_push(ctx,.08f);if(!s->projectTabActive){MenuItem actions[]={{"Clear Console",1},{"Refresh Console",2}};if(nk_menu_begin_label(ctx,"...",NK_TEXT_CENTERED,nk_vec2(170,62))){for(int i=0;i<2;++i){nk_layout_row_dynamic(ctx,24,1);if(nk_menu_item_label(ctx,actions[i].label,NK_TEXT_LEFT)){if(actions[i].id==1)s->frame->clearNuklearConsole();else s->frame->refreshNuklearConsole();}}nk_menu_end(ctx);}}else if(nk_button_label(ctx,"...")){s->projectContextOpen=true;s->projectMenuX=panelBounds.x+panelBounds.w-260;s->projectMenuY=panelBounds.y+30;}
		nk_layout_row_end(ctx);nk_rule_horizontal(ctx,nk_rgb(60,67,78),false);
		if(s->projectTabActive){drawProjectBrowser(s,ctx);}else{
		int count=s->frame->nuklearConsoleCount(),first=max(0,count-5);
		if(!count){nk_layout_row_dynamic(ctx,30,1);nk_label(ctx,"Build and runtime diagnostics will appear here.",NK_TEXT_LEFT);}
		struct nk_style_button savedButton=ctx->style.button;
		ctx->style.button.normal=nk_style_item_color(nk_rgba(0,0,0,0));ctx->style.button.hover=nk_style_item_color(nk_rgb(39,51,67));ctx->style.button.active=nk_style_item_color(nk_rgb(48,67,91));
		ctx->style.button.text_normal=nk_rgb(224,230,239);ctx->style.button.text_hover=nk_rgb(242,246,252);ctx->style.button.text_active=nk_rgb(255,255,255);ctx->style.button.border=0;ctx->style.button.rounding=4;ctx->style.button.padding=nk_vec2(5,2);
		float rowWidth=min(720.0f,max(0.0f,(float)s->width-48.0f));
		for(int i=first;i<count;++i){NuklearConsoleEntry entry=s->frame->nuklearConsoleEntry(i);
			string rowText=entry.summary;
			if(!entry.file.empty()){char where[320];const char *base=entry.file.c_str();size_t slash=entry.file.find_last_of("\\/");if(slash!=string::npos)base=entry.file.c_str()+slash+1;sprintf_s(where,"%s:%d:%d",base,entry.line,entry.column);rowText+="  "+string(where);}
			if(!entry.details.empty())rowText+="  "+entry.details;
			nk_layout_row_begin(ctx,NK_STATIC,25,2);nk_layout_row_push(ctx,28);struct nk_rect icon=nk_widget_bounds(ctx);drawConsoleWarningIcon(nk_window_get_canvas(ctx),icon.x+2,icon.y+5,entry.warning);
			nk_layout_row_push(ctx,max(0.0f,rowWidth-28));if(nk_button_label(ctx,rowText.c_str()))s->frame->openNuklearConsoleLocation(i);nk_layout_row_end(ctx);
		}
		ctx->style.button=savedButton;
		}
	}
	nk_group_end(ctx);
}

static void draw(SurfaceState *s){
	struct nk_context *ctx=s->context;
	if(s->frame->nuklearAlertPending())s->alertOpen=true;
	if(s->activeTab!=s->frame->nuklearCurrentTab()) loadEditor(s);
	int width=s->width,height=s->height;
	struct nk_vec2 oldPadding=ctx->style.window.padding;
	struct nk_vec2 oldSpacing=ctx->style.window.spacing;
	float oldBorder=ctx->style.window.border;
	ctx->style.window.padding=nk_vec2(0,0);
	ctx->style.window.spacing=nk_vec2(4,3);
	ctx->style.window.border=0;
	if(nk_begin(ctx,"BlitzDX",nk_rect(0,0,(float)width,(float)height),NK_WINDOW_NO_SCROLLBAR)){
		float consoleHeight=s->compactChrome?0.0f:(float)min(190,max(130,height/3));
		float contentHeight=(float)max(1,height-80-(int)consoleHeight-12);
		nk_menubar_begin(ctx);
		bool menuPopup=false;
		MenuItem fileItems[]={{"New",ID_NEW},{"Open...",ID_OPEN},{0,0},{"Close",ID_CLOSE},{"Close All",ID_CLOSEALL},{0,0},{"Save",ID_SAVE},{"Save As...",ID_SAVEAS},{"Save All",ID_SAVEALL},{0,0},{"Next File",ID_CTRLTAB},{"Previous File",ID_CTRLSHIFTTAB},{0,0},{"Print...",ID_PRINT},{0,0},{"Exit",ID_EXIT}};
		MenuItem editItems[]={{"Cut",ID_CUT},{"Copy",ID_COPY},{"Paste",ID_PASTE},{0,0},{"Select All",ID_SELECTALL},{0,0},{"Find...",ID_FIND},{"Find Next",ID_FINDNEXT},{"Replace...",ID_REPLACE},{0,0},{"Show Toolbars?",ID_ESCAPE}};
		MenuItem programItems[]={{"Run program",ID_EXECUTE},{"Run program again",ID_REEXECUTE},{"Check for errors",ID_COMPILE},{"Create Executable...",ID_PUBLISH},{0,0},{"Program Command Line...",ID_COMMANDLINE}};
		MenuItem helpItems[]={{"Home",ID_HOME},{"Back",ID_BACK},{"Forward",ID_FORWARD},{0,0},{"Command Reference",ID_HELP_COMMANDS},{"Language Reference",ID_HELP_LANGUAGE},{"Autodoc",ID_AUTODOC},{"Credits",ID_HELP_CREDITS},{0,0},{"Quick command help",ID_QUICKHELP},{"About Blitz3D",ID_ABOUT},{"Developer Access",ID_DEVELOPER_ACCESS}};
		MenuItem settingMenuEntries[]={{"BlitzDX IDE...",ID_BLITZIDE_SETTINGS},{0,0},{"Change Renderer...",ID_CHANGE_RENDERER}};
		nk_layout_row_begin(ctx,NK_STATIC,25,6);
		nk_layout_row_push(ctx,6);nk_spacing(ctx,1);
		nk_layout_row_push(ctx,64);menuPopup|=menu(s,"File",fileItems,_countof(fileItems));
		nk_layout_row_push(ctx,64);menuPopup|=menu(s,"Edit",editItems,_countof(editItems));
		nk_layout_row_push(ctx,76);menuPopup|=menu(s,"Program",programItems,_countof(programItems));
		nk_layout_row_push(ctx,76);menuPopup|=menu(s,"Settings",settingMenuEntries,3);
		nk_layout_row_push(ctx,55);menuPopup|=menu(s,"Help",helpItems,_countof(helpItems));
		nk_layout_row_end(ctx);nk_menubar_end(ctx);
		s->frame->setNuklearMenuPopup(menuPopup||s->aboutOpen||s->settingsOpen||s->rendererOpen||s->commandLineOpen||s->findOpen||s->developerOpen||s->alertOpen||s->frame->nuklearCloseConfirmationPending()||s->frame->nuklearPublishConfirmationPending());
		nk_layout_row_static(ctx,28,64,7);
		if(nk_button_label(ctx,"New")) command(s,ID_NEW);if(nk_button_label(ctx,"Open")) command(s,ID_OPEN);if(nk_button_label(ctx,"Save")) command(s,ID_SAVE);if(nk_button_label(ctx,"Close")) command(s,ID_CLOSE);if(nk_button_label(ctx,"Find")) command(s,ID_FIND);if(nk_button_label(ctx,"Run")) command(s,ID_EXECUTE);if(nk_button_label(ctx,"Build")) command(s,ID_COMPILE);
		int tabs=s->frame->nuklearTabCount();
		{
			nk_layout_row_dynamic(ctx,27,tabs+1);
			struct nk_rect viewportTab=nk_widget_bounds(ctx);if(nk_button_label(ctx,"Viewport"))s->viewportActive=true;if(s->viewportActive){float pulse=.5f+.5f*(float)sin(GetTickCount64()/240.0);nk_fill_rect(nk_window_get_canvas(ctx),nk_rect(viewportTab.x+3,viewportTab.y+viewportTab.h-3,max(0.0f,viewportTab.w-6),2),1,nk_rgb((int)(86+42*pulse),(int)(127+45*pulse),(int)(168+40*pulse)));}
			// Selecting a tab changes native MFC windows; defer it until drawing ends.
			for(int i=0;i<tabs;++i){struct nk_rect tabRect=nk_widget_bounds(ctx);string label=s->frame->nuklearTabText(i);if(nk_button_label(ctx,label.c_str())){s->viewportActive=false;PostMessage(s->frame->GetSafeHwnd(),WM_NUKLEAR_TAB_SELECT,(WPARAM)i,0);}if(!s->viewportActive&&i==s->frame->nuklearCurrentTab()){float pulse=.5f+.5f*(float)sin(GetTickCount64()/240.0);struct nk_rect marker=nk_rect(tabRect.x+3,tabRect.y+tabRect.h-3,max(0.0f,tabRect.w-6),2);nk_fill_rect(nk_window_get_canvas(ctx),marker,1,nk_rgb((int)(86+42*pulse),(int)(127+45*pulse),(int)(168+40*pulse)));}}
			if(s->viewportActive){drawViewport(s,contentHeight);}
			else if(s->frame->nuklearCurrentIsEditor()){
			float editorHeight=contentHeight;
			int lineCount=1;for(int i=0;i<s->textLength;++i) if(s->text[i]=='\n') ++lineCount;
			nk_layout_row_begin(ctx,NK_STATIC,editorHeight,2);
			nk_layout_row_push(ctx,42);
			nk_spacing(ctx,1);
			nk_layout_row_push(ctx,max(1,width-52));
			if(s->focusEditor){nk_edit_focus(ctx,NK_EDIT_ALWAYS_INSERT_MODE);s->focusEditor=false;}
			struct nk_rect editorRect=nk_widget_bounds(ctx);
			struct nk_style_edit savedEditStyle=ctx->style.edit;
			ctx->style.edit.text_normal=ctx->style.edit.text_hover=ctx->style.edit.text_active=nk_rgba(0,0,0,0);
			ctx->style.edit.selected_text_normal=ctx->style.edit.selected_text_hover=nk_rgba(0,0,0,0);
			ctx->style.edit.cursor_normal=ctx->style.edit.cursor_hover=ctx->style.edit.cursor_text_normal=ctx->style.edit.cursor_text_hover=nk_rgba(0,0,0,0);
			nk_edit_string(ctx,NK_EDIT_BOX,s->text.data(),&s->textLength,TextLimit,nk_filter_default);
			ctx->style.edit=savedEditStyle;
			struct nk_command_buffer *canvas=nk_window_get_canvas(ctx);
			struct nk_rect previousClip=canvas->clip;
			float editX=editorRect.x+savedEditStyle.padding.x+savedEditStyle.border;
			float editY=editorRect.y+savedEditStyle.padding.y+savedEditStyle.border;
			float editW=max(0.0f,editorRect.w-2*(savedEditStyle.padding.x+savedEditStyle.border));
			float editH=max(0.0f,editorRect.h-2*(savedEditStyle.padding.y+savedEditStyle.border));
			struct nk_rect textClip=nk_rect(editX,editY,editW,editH);
			nk_push_scissor(canvas,textClip);
			const struct nk_user_font *font=ctx->style.font;
			float rowHeight=font->height+savedEditStyle.row_padding,scrollY=ctx->text_edit.scrollbar.y;
			float originX=textClip.x-ctx->text_edit.scrollbar.x;
			float originY=textClip.y;
			int lineNo=0;
			int selectionStart=min(ctx->text_edit.select_start,ctx->text_edit.select_end),selectionEnd=max(ctx->text_edit.select_start,ctx->text_edit.select_end);
			for(int start=0;start<s->textLength;){
				int end=start;while(end<s->textLength&&s->text[end]!='\n'&&s->text[end]!='\r')++end;
				float y=originY+lineNo*rowHeight-scrollY;
				if(y+rowHeight>=textClip.y&&y<=textClip.y+textClip.h){
					int selectedBegin=max(selectionStart,start),selectedEndOnLine=min(selectionEnd,end);
					if(selectedEndOnLine>selectedBegin){float sx=originX+textWidth(font,s->text.data()+start,selectedBegin-start);float sw=textWidth(font,s->text.data()+selectedBegin,selectedEndOnLine-selectedBegin);nk_fill_rect(canvas,nk_rect(sx,y,max(1.0f,sw),rowHeight),0,nk_rgba(54,105,177,190));}
					drawSyntaxLine(s,textClip,originX,y,s->text.data()+start,end-start);
				}
				while(end<s->textLength&&(s->text[end]=='\n'||s->text[end]=='\r')){if(s->text[end]=='\n')++lineNo;++end;}
				if(end==start&&end<s->textLength)++end;
				start=end;
			}
			struct nk_rect gutterClip=nk_rect(max(0.0f,editorRect.x-46),textClip.y,42,textClip.h);
			nk_push_scissor(canvas,gutterClip);
			for(int line=0;line<lineCount;++line){
				float y=originY+line*rowHeight-scrollY;
				if(y+rowHeight<gutterClip.y||y>gutterClip.y+gutterClip.h)continue;
				string number=std::to_string(line+1);
				float w=textWidth(font,number.c_str(),(int)number.size());
				struct nk_rect numberRect=nk_rect(gutterClip.x+gutterClip.w-w-4,y,w+1,font->height+2);
				nk_draw_text(canvas,numberRect,number.c_str(),(int)number.size(),font,nk_rgba(0,0,0,0),nk_rgb(116,126,143));
			}
			nk_push_scissor(canvas,textClip);
			int cursor=min(ctx->text_edit.cursor,s->textLength),cursorLine=0,cursorStart=0;
			for(int i=0;i<cursor;++i)if(s->text[i]=='\n'){++cursorLine;cursorStart=i+1;}
			if(ctx->text_edit.active&&(GetTickCount64()/500)%2==0){float cx=originX+textWidth(font,s->text.data()+cursorStart,cursor-cursorStart);float cy=originY+cursorLine*rowHeight-scrollY;if(cy>=textClip.y&&cy+rowHeight<=textClip.y+textClip.h)nk_stroke_line(canvas,cx,cy+1,cx,cy+rowHeight-1,1.2f,nk_rgb(220,224,232));}
			nk_push_scissor(canvas,previousClip);
			nk_layout_row_end(ctx);
			}else{nk_layout_row_dynamic(ctx,contentHeight,1);nk_spacing(ctx,1);}
		}
		s->text[s->textLength]=0;
		if(tabs&&s->frame->nuklearCurrentIsEditor()){string edited(s->text.data(),s->textLength);if(edited!=s->lastSyncedText){s->frame->nuklearSetText(edited,ctx->text_edit.cursor);s->lastSyncedText.swap(edited);}s->frame->nuklearSetSelection(ctx->text_edit.cursor,ctx->text_edit.select_start,ctx->text_edit.select_end);}
		if(!s->compactChrome)drawConsole(s,(int)consoleHeight);
	}
	nk_end(ctx);
	ctx->style.window.padding=oldPadding;
	ctx->style.window.spacing=oldSpacing;
	ctx->style.window.border=oldBorder;
	drawPanels(s);
}

static void render(SurfaceState *s){
	UINT index=s->swapChain->GetCurrentBackBufferIndex();if(index>=FrameCount||!s->targets[index])return;waitFrame(s,index);
	if(FAILED(s->allocators[index]->Reset())||FAILED(s->commandList->Reset(s->allocators[index].Get(),0)))return;
	D3D12_RESOURCE_BARRIER barrier={};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;barrier.Transition.pResource=s->targets[index].Get();barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PRESENT;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;s->commandList->ResourceBarrier(1,&barrier);
	D3D12_CPU_DESCRIPTOR_HANDLE rtv=s->rtvHeap->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=index*s->rtvStride;s->commandList->OMSetRenderTargets(1,&rtv,FALSE,0);
	const float clear[]={0.075f,0.085f,0.105f,1};s->commandList->ClearRenderTargetView(rtv,clear,0,0);
	nk_d3d12_render(s->commandList.Get(),NK_ANTI_ALIASING_ON);
	barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PRESENT;s->commandList->ResourceBarrier(1,&barrier);if(FAILED(s->commandList->Close()))return;ID3D12CommandList *lists[]={s->commandList.Get()};s->queue->ExecuteCommandLists(1,lists);s->swapChain->Present(1,0);
	UINT64 fenceValue=s->nextFenceValue+1;
	if(SUCCEEDED(s->queue->Signal(s->fence.Get(),fenceValue))){s->nextFenceValue=fenceValue;s->fenceValues[index]=fenceValue;}
	else OutputDebugStringA("BlitzDX IDE: Could not signal the Nuklear frame fence.\n");
}

static LRESULT CALLBACK surfaceProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
	SurfaceState *s=(SurfaceState*)GetWindowLongPtr(hwnd,GWLP_USERDATA);
	if(msg==WM_NCCREATE){CREATESTRUCT *cs=(CREATESTRUCT*)lp;s=(SurfaceState*)cs->lpCreateParams;SetWindowLongPtr(hwnd,GWLP_USERDATA,(LONG_PTR)s);}
	if(s&&s->context&&msg==WM_KEYDOWN&&s->viewportActive&&!s->context->text_edit.active){if(wp=='1'||wp==VK_NUMPAD1){s->gizmoMode=0;return 0;}if(wp=='2'||wp==VK_NUMPAD2){s->gizmoMode=1;return 0;}if(wp=='3'||wp==VK_NUMPAD3){s->gizmoMode=2;return 0;}}
	if(s&&s->context&&(msg==WM_CAPTURECHANGED||msg==WM_CANCELMODE)){s->gizmoDragging=false;nk_input_button(s->context,NK_BUTTON_LEFT,0,0,0);nk_input_button(s->context,NK_BUTTON_RIGHT,0,0,0);nk_input_button(s->context,NK_BUTTON_MIDDLE,0,0,0);}
	if(msg==WM_LBUTTONDOWN) SetFocus(hwnd);
	if(s&&s->context){if(nk_d3d12_handle_event(hwnd,msg,wp,lp)) return 0;}
	switch(msg){
	case WM_CREATE:if(!initialize(s,hwnd)) return -1;SetTimer(hwnd,1,16,0);return 0;
	case WM_NUKLEAR_COMMAND:if(s){command(s,(UINT)wp);return 0;}break;
	case WM_SIZE:
		if(s&&s->swapChain&&wp!=SIZE_MINIMIZED){
			int width=LOWORD(lp),height=HIWORD(lp);
			if(width>0&&height>0){
				if(s->rendering){s->pendingWidth=width;s->pendingHeight=height;s->resizePending=true;}
				else resizeSurface(s,width,height);
			}
		}
		return 0;
	case WM_TIMER:
		if(s&&s->initialized&&IsWindowEnabled(GetParent(hwnd))){
			if(s->reloadEditorNextFrame){loadEditor(s);s->reloadEditorNextFrame=false;}
			s->rendering=true;nk_input_end(s->context);draw(s);render(s);nk_input_begin(s->context);s->rendering=false;
			if(s->resizePending){int width=s->pendingWidth,height=s->pendingHeight;s->resizePending=false;resizeSurface(s,width,height);}
		}
		return 0;
	case WM_DESTROY:if(s){KillTimer(hwnd,1);waitForGPU(s);delete s;}return 0;
	case WM_ERASEBKGND:return 1;
	}
	return DefWindowProc(hwnd,msg,wp,lp);
}

static LRESULT CALLBACK consolePaneProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
	MainFrame *frame=(MainFrame*)GetWindowLongPtr(hwnd,GWLP_USERDATA);
	if(msg==WM_NCCREATE){CREATESTRUCTW *create=(CREATESTRUCTW*)lp;frame=(MainFrame*)create->lpCreateParams;SetWindowLongPtr(hwnd,GWLP_USERDATA,(LONG_PTR)frame);}
	switch(msg){
	case WM_ERASEBKGND:return 1;
	case WM_PAINT:{
		PAINTSTRUCT ps;HDC dc=BeginPaint(hwnd,&ps);RECT r;GetClientRect(hwnd,&r);
		HBRUSH bg=CreateSolidBrush(RGB(24,28,35)),header=CreateSolidBrush(RGB(31,36,45));
		FillRect(dc,&r,bg);RECT hr=r;hr.bottom=min(r.bottom,36);FillRect(dc,&hr,header);
		SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(227,233,242));
		HFONT title=CreateFontW(-15,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,FF_MODERN,L"Cascadia Code");
		HFONT body=CreateFontW(-14,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,FF_MODERN,L"Cascadia Code");
		HFONT regular=(HFONT)SelectObject(dc,title);RECT tx={14,0,r.right-150,35};DrawTextA(dc,"CONSOLE",-1,&tx,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
		SelectObject(dc,body);SetTextColor(dc,RGB(151,164,181));string status=frame?frame->nuklearStatus():"Ready";RECT sr={110,0,r.right-52,35};DrawTextA(dc,status.c_str(),(int)status.size(),&sr,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
		HPEN hp=CreatePen(PS_SOLID,1,RGB(56,67,82));HPEN oldPen=(HPEN)SelectObject(dc,hp);MoveToEx(dc,0,35,0);LineTo(dc,r.right,35);
		for(int k=0;k<3;++k){HBRUSH dot=CreateSolidBrush(RGB(177,190,207));HBRUSH oldBrush=(HBRUSH)SelectObject(dc,dot);int x=r.right-24+k*5;Ellipse(dc,x,15,x+3,18);SelectObject(dc,oldBrush);DeleteObject(dot);}
		int rowRight=min(r.right-8,734);
		if(frame){int count=frame->nuklearConsoleCount(),first=max(0,count-5),visible=max(0,(r.bottom-42)/27);first=max(first,count-visible);
			if(!count){SetTextColor(dc,RGB(135,148,166));RECT empty={15,46,r.right-15,r.bottom-6};DrawTextA(dc,"Run or build a program to see diagnostics here.",-1,&empty,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);}
			for(int i=first;i<count;++i){int y=42+(i-first)*27;NuklearConsoleEntry entry=frame->nuklearConsoleEntry(i);
				RECT row={6,y+1,rowRight,y+25};HBRUSH rowBrush=CreateSolidBrush(RGB(31,36,45));FillRect(dc,&row,rowBrush);DeleteObject(rowBrush);
				HBRUSH icon=CreateSolidBrush(entry.warning?RGB(210,153,34):RGB(248,81,73));HBRUSH oldBrush=(HBRUSH)SelectObject(dc,icon);HPEN noPen=(HPEN)SelectObject(dc,GetStockObject(NULL_PEN));Ellipse(dc,14,y+5,28,y+19);SelectObject(dc,oldBrush);SelectObject(dc,noPen);DeleteObject(icon);
				HPEN mark=CreatePen(PS_SOLID,2,RGB(24,28,35));oldPen=(HPEN)SelectObject(dc,mark);MoveToEx(dc,21,y+8,0);LineTo(dc,21,y+13);Ellipse(dc,20,y+15,22,y+17);SelectObject(dc,oldPen);DeleteObject(mark);
				SelectObject(dc,title);SetTextColor(dc,RGB(230,235,243));RECT summary={38,y,rowRight-14,y+26};DrawTextA(dc,entry.summary.c_str(),(int)entry.summary.size(),&summary,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
				SIZE summarySize={0,0};GetTextExtentPoint32A(dc,entry.summary.c_str(),(int)entry.summary.size(),&summarySize);
				string detail=entry.details;if(!entry.file.empty()){char location[320];const char *base=entry.file.c_str();size_t slash=entry.file.find_last_of("\\/");if(slash!=string::npos)base=entry.file.c_str()+slash+1;sprintf_s(location,"%s:%d:%d  ",base,entry.line,entry.column);detail=string(location)+detail;}
				SelectObject(dc,body);SetTextColor(dc,RGB(190,201,216));int detailX=min(rowRight-14,38+summarySize.cx+14);RECT dr={detailX,y,rowRight-14,y+26};DrawTextA(dc,detail.c_str(),(int)detail.size(),&dr,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
			}
		}
		SelectObject(dc,regular);SelectObject(dc,GetStockObject(BLACK_PEN));DeleteObject(title);DeleteObject(body);DeleteObject(hp);DeleteObject(bg);DeleteObject(header);EndPaint(hwnd,&ps);return 0;
	}
	case WM_LBUTTONUP:{int x=GET_X_LPARAM(lp),y=GET_Y_LPARAM(lp);if(!frame) return 0;
		RECT client;GetClientRect(hwnd,&client);
		int rowRight=min(client.right-8,734);
		if(y<36&&x>=client.right-42){HMENU menu=CreatePopupMenu();AppendMenuW(menu,MF_STRING,1,L"Clear Console");AppendMenuW(menu,MF_STRING,2,L"Refresh Console");POINT p={x,y};ClientToScreen(hwnd,&p);UINT action=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,hwnd,0);DestroyMenu(menu);if(action==1)frame->clearNuklearConsole();else if(action==2)frame->refreshNuklearConsole();return 0;}
		int count=frame->nuklearConsoleCount(),first=max(0,count-5),visible=max(0,(client.bottom-42)/27);first=max(first,count-visible);int row=(y-42)/27,index=first+row;if(y>=42&&x<=rowRight&&row>=0&&index<count)frame->openNuklearConsoleLocation(index);return 0;
	}
	case WM_SIZE:InvalidateRect(hwnd,0,FALSE);return 0;
	}
	return DefWindowProc(hwnd,msg,wp,lp);
}
}

HWND CreateNuklearSurface(HWND parent,MainFrame *frame){
	static bool registered=false;if(!registered){WNDCLASSW wc={};wc.lpfnWndProc=surfaceProc;wc.hInstance=GetModuleHandle(0);wc.lpszClassName=SurfaceClass;wc.hCursor=LoadCursor(0,IDC_ARROW);if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return 0;registered=true;}
	RECT r;GetClientRect(parent,&r);SurfaceState *state=new SurfaceState(frame);
	HWND hwnd=CreateWindowExW(0,SurfaceClass,L"",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS,0,0,r.right,r.bottom,parent,0,GetModuleHandle(0),state);
	if(!hwnd) delete state;else SetFocus(hwnd);return hwnd;
}

HWND CreateNuklearConsolePane(HWND parent,MainFrame *frame){
	static bool registered=false;if(!registered){WNDCLASSW wc={};wc.lpfnWndProc=consolePaneProc;wc.hInstance=GetModuleHandle(0);wc.lpszClassName=ConsolePaneClass;wc.hCursor=LoadCursor(0,IDC_ARROW);if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return 0;registered=true;}
	HWND hwnd=CreateWindowExW(0,ConsolePaneClass,L"",WS_CHILD|WS_CLIPSIBLINGS,0,0,0,0,parent,0,GetModuleHandle(0),frame);return hwnd;
}

void ResizeNuklearSurface(HWND surface,int width,int height){if(!surface)return;RECT current={};GetClientRect(surface,&current);UINT flags=SWP_NOACTIVATE;if(current.right==width&&current.bottom==height)flags|=SWP_NOMOVE|SWP_NOSIZE;SetWindowPos(surface,HWND_TOP,0,0,width,height,flags);}
void ResizeNuklearConsolePane(HWND pane,int y,int width,int height,bool show){if(!pane)return;UINT flags=SWP_NOACTIVATE|(show?SWP_SHOWWINDOW:SWP_HIDEWINDOW);SetWindowPos(pane,HWND_TOP,0,y,width,height,flags);if(show)InvalidateRect(pane,0,FALSE);}
void SetNuklearCompactChrome(HWND surface,bool compact){if(!surface)return;SurfaceState *s=(SurfaceState*)GetWindowLongPtr(surface,GWLP_USERDATA);if(s){s->compactChrome=compact;InvalidateRect(surface,0,FALSE);}}
void DestroyNuklearSurface(HWND surface){if(surface&&IsWindow(surface)) DestroyWindow(surface);}
void PostNuklearCommand(HWND surface,UINT id){if(surface&&IsWindow(surface))PostMessage(surface,WM_NUKLEAR_COMMAND,(WPARAM)id,0);}
