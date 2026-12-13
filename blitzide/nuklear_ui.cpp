#include "stdafx.h"
#include "nuklear_ui.h"
#include "mainframe.h"
#include "resource.h"
#include "prefs.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <vector>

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
const UINT FrameCount=2;
const int TextLimit=1024*1024-1;
struct MenuItem{const char *label;UINT id;};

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
	UINT rtvStride;
	int width,height;
	struct nk_context *context;
	vector<char> text;
	string lastSyncedText;
	int textLength;
	int activeTab;
	bool focusEditor;
	bool initialized;
	SurfaceState(MainFrame *owner):frame(owner),fenceEvent(0),rtvStride(0),width(0),height(0),context(0),text(TextLimit+1),textLength(0),activeTab(-1),focusEditor(false),initialized(false){
		memset(fenceValues,0,sizeof(fenceValues));	text[0]=0;
	}
	~SurfaceState(){
		if(initialized) nk_d3d12_shutdown();
		if(fenceEvent) CloseHandle(fenceEvent);
	}
};

static void loadEditor(SurfaceState *s);

static void command(SurfaceState *s,UINT id){
	if(s->context&&s->frame->nuklearCurrentIsEditor()) s->frame->nuklearSetSelection(s->context->text_edit.cursor,s->context->text_edit.select_start,s->context->text_edit.select_end);
	SendMessage(s->frame->GetSafeHwnd(),WM_COMMAND,id,0);
	if(id==ID_CUT||id==ID_PASTE||id==ID_SELECTALL||id==ID_FIND||id==ID_FINDNEXT||id==ID_REPLACE) loadEditor(s);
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
	struct nk_font_atlas *atlas=0;nk_d3d12_font_stash_begin(&atlas);
	WCHAR exe[MAX_PATH];GetModuleFileNameW(0,exe,MAX_PATH);WCHAR *slash=wcsrchr(exe,L'\\');if(slash) *(slash+1)=0;
	wcscat_s(exe,MAX_PATH,L"fonts\\JetBrainsMono-Regular.ttf");
	char fontPath[MAX_PATH];WideCharToMultiByte(CP_ACP,0,exe,-1,fontPath,MAX_PATH,0,0);
	struct nk_font *font=nk_font_atlas_add_from_file(atlas,fontPath,15,0);if(font) nk_style_set_font(s->context,&font->handle);
	if(FAILED(s->allocators[0]->Reset())||FAILED(s->commandList->Reset(s->allocators[0].Get(),0))) return false;
	nk_d3d12_font_stash_end(s->commandList.Get());
	if(FAILED(s->commandList->Close())) return false;
	ID3D12CommandList *lists[]={s->commandList.Get()};s->queue->ExecuteCommandLists(1,lists);
	s->initialized=true;
	nk_input_begin(s->context);
	return true;
}

static void waitFrame(SurfaceState *s,UINT index){
	UINT64 value=s->fenceValues[index];if(s->fence->GetCompletedValue()<value){s->fence->SetEventOnCompletion(value,s->fenceEvent);WaitForSingleObject(s->fenceEvent,INFINITE);}
}

static void loadEditor(SurfaceState *s){
	s->activeTab=s->frame->nuklearCurrentTab();
	s->focusEditor=s->activeTab>=0;
	string contents=s->frame->nuklearCurrentText();
	s->lastSyncedText=contents;
	s->textLength=min((int)contents.size(),TextLimit);if(s->textLength) memcpy(s->text.data(),contents.data(),s->textLength);s->text[s->textLength]=0;
	if(s->context){int cursor=min(s->frame->nuklearTextCursor(),s->textLength);s->context->text_edit.cursor=cursor;s->context->text_edit.select_start=cursor;s->context->text_edit.select_end=cursor;s->context->text_edit.scrollbar.y=0;}
}

static void menu(SurfaceState *s,const char *title,const MenuItem *items,int count){
	struct nk_context *ctx=s->context;
	if(nk_menu_begin_label(ctx,title,NK_TEXT_LEFT,nk_vec2(190,(float)max(70,s->height-50)))){
		for(int i=0;i<count;++i){
			nk_layout_row_dynamic(ctx,23,1);
			if(items[i].id==0) nk_rule_horizontal(ctx,nk_rgb(65,71,82),false);
			else if(nk_menu_item_label(ctx,items[i].label,NK_TEXT_LEFT)) command(s,items[i].id);
		}
		nk_menu_end(ctx);
	}
}

static void draw(SurfaceState *s){
	struct nk_context *ctx=s->context;
	if(s->activeTab!=s->frame->nuklearCurrentTab()) loadEditor(s);
	int width=s->width,height=s->height;
	struct nk_vec2 oldPadding=ctx->style.window.padding;
	struct nk_vec2 oldSpacing=ctx->style.window.spacing;
	float oldBorder=ctx->style.window.border;
	ctx->style.window.padding=nk_vec2(0,0);
	ctx->style.window.spacing=nk_vec2(4,3);
	ctx->style.window.border=0;
	if(nk_begin(ctx,"BlitzDX",nk_rect(0,0,(float)width,(float)height),NK_WINDOW_NO_SCROLLBAR)){
		nk_menubar_begin(ctx);
		MenuItem fileItems[]={{"New\tCtrl+N",ID_NEW},{"Open...\tCtrl+O",ID_OPEN},{0,0},{"Close\tCtrl+F4",ID_CLOSE},{"Close All",ID_CLOSEALL},{0,0},{"Save\tCtrl+S",ID_SAVE},{"Save As...",ID_SAVEAS},{"Save All",ID_SAVEALL},{0,0},{"Next File\tCtrl+Tab",ID_CTRLTAB},{"Previous File\tCtrl+Shift+Tab",ID_CTRLSHIFTTAB},{0,0},{"Print...\tCtrl+P",ID_PRINT},{0,0},{"Exit",ID_EXIT}};
		MenuItem editItems[]={{"Cut\tCtrl+X",ID_CUT},{"Copy\tCtrl+C",ID_COPY},{"Paste\tCtrl+V",ID_PASTE},{0,0},{"Select All\tCtrl+A",ID_SELECTALL},{0,0},{"Find...\tCtrl+F",ID_FIND},{"Find Next\tF3",ID_FINDNEXT},{"Replace...\tCtrl+R",ID_REPLACE},{0,0},{"Show Toolbars?\tShift+Esc",ID_ESCAPE}};
		MenuItem programItems[]={{"Run program\tF5",ID_EXECUTE},{"Run program again\tF6",ID_REEXECUTE},{"Check for errors\tF7",ID_COMPILE},{"Create Executable...",ID_PUBLISH},{0,0},{"Program Command Line...",ID_COMMANDLINE},{prefs.prg_debug?"Debug Enabled?  [x]":"Debug Enabled?  [ ]",ID_DEBUG}};
		MenuItem helpItems[]={{"Home\tCtrl+H",ID_HOME},{"Back",ID_BACK},{"Forward",ID_FORWARD},{0,0},{"Command Reference",ID_HELP_COMMANDS},{"Language Reference",ID_HELP_LANGUAGE},{"Autodoc",ID_AUTODOC},{"Credits",ID_HELP_CREDITS},{0,0},{"Quick command help\tF1",ID_QUICKHELP},{"About Blitz3D",ID_ABOUT},{"Developer Access",ID_DEVELOPER_ACCESS}};
		MenuItem settingMenuEntries[]={{"BlitzDX IDE...",ID_BLITZIDE_SETTINGS},{0,0},{"Change Renderer...",ID_CHANGE_RENDERER}};
		nk_layout_row_begin(ctx,NK_STATIC,25,6);
		nk_layout_row_push(ctx,6);nk_spacing(ctx,1);
		nk_layout_row_push(ctx,64);menu(s,"File",fileItems,_countof(fileItems));
		nk_layout_row_push(ctx,64);menu(s,"Edit",editItems,_countof(editItems));
		nk_layout_row_push(ctx,76);menu(s,"Program",programItems,_countof(programItems));
		nk_layout_row_push(ctx,76);menu(s,"Settings",settingMenuEntries,3);
		nk_layout_row_push(ctx,55);menu(s,"Help",helpItems,_countof(helpItems));
		nk_layout_row_end(ctx);nk_menubar_end(ctx);
		nk_layout_row_static(ctx,28,64,8);
		if(nk_button_label(ctx,"New")) command(s,ID_NEW);if(nk_button_label(ctx,"Open")) command(s,ID_OPEN);if(nk_button_label(ctx,"Save")) command(s,ID_SAVE);if(nk_button_label(ctx,"Close")) command(s,ID_CLOSE);if(nk_button_label(ctx,"Find")) command(s,ID_FIND);if(nk_button_label(ctx,"Run")) command(s,ID_EXECUTE);if(nk_button_label(ctx,"Compile")) command(s,ID_COMPILE);if(nk_button_label(ctx,"Debug")) command(s,ID_DEBUG);
		int tabs=s->frame->nuklearTabCount();
		if(tabs){
			nk_layout_row_dynamic(ctx,27,tabs);
			for(int i=0;i<tabs;++i){string label=s->frame->nuklearTabText(i);if(nk_button_label(ctx,label.c_str())){s->frame->nuklearSelectTab(i);loadEditor(s);}}
			if(s->frame->nuklearCurrentIsEditor()){
			float editorHeight=(float)max(100,height-110);
			int lineCount=1;for(int i=0;i<s->textLength;++i) if(s->text[i]=='\n') ++lineCount;
			int firstLine=max(0,(int)(ctx->text_edit.scrollbar.y/18.0f));
			int visibleLines=max(1,(int)(editorHeight/18.0f)+2);
			string lineNumbers;for(int line=firstLine+1;line<=min(lineCount,firstLine+visibleLines);++line){lineNumbers+=std::to_string(line);if(line<min(lineCount,firstLine+visibleLines))lineNumbers+='\n';}
			nk_layout_row_begin(ctx,NK_DYNAMIC,editorHeight,2);
			nk_layout_row_push(ctx,42);
			nk_label_colored(ctx,lineNumbers.c_str(),NK_TEXT_RIGHT,nk_rgb(116,126,143));
			nk_layout_row_push(ctx,1);
			if(s->focusEditor){nk_edit_focus(ctx,NK_EDIT_ALWAYS_INSERT_MODE);s->focusEditor=false;}
			nk_edit_string(ctx,NK_EDIT_BOX,s->text.data(),&s->textLength,TextLimit,nk_filter_default);
			nk_layout_row_end(ctx);
			}else{nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Help",NK_TEXT_LEFT);}
		}else{nk_layout_row_dynamic(ctx,27,1);nk_label(ctx,"Welcome to BlitzDX",NK_TEXT_LEFT);nk_layout_row_dynamic(ctx,24,1);nk_label(ctx,"Open or create a BlitzBasic file to start editing.",NK_TEXT_LEFT);}
		s->text[s->textLength]=0;
		if(tabs&&s->frame->nuklearCurrentIsEditor()){string edited(s->text.data(),s->textLength);if(edited!=s->lastSyncedText){s->frame->nuklearSetText(edited,ctx->text_edit.cursor);s->lastSyncedText.swap(edited);}s->frame->nuklearSetSelection(ctx->text_edit.cursor,ctx->text_edit.select_start,ctx->text_edit.select_end);}
		nk_layout_row_dynamic(ctx,21,1);string status=s->frame->nuklearStatus();nk_label(ctx,status.c_str(),NK_TEXT_LEFT);
	}
	nk_end(ctx);
	ctx->style.window.padding=oldPadding;
	ctx->style.window.spacing=oldSpacing;
	ctx->style.window.border=oldBorder;
}

static void render(SurfaceState *s){
	UINT index=s->swapChain->GetCurrentBackBufferIndex();waitFrame(s,index);
	s->allocators[index]->Reset();s->commandList->Reset(s->allocators[index].Get(),0);
	D3D12_RESOURCE_BARRIER barrier={};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;barrier.Transition.pResource=s->targets[index].Get();barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PRESENT;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;s->commandList->ResourceBarrier(1,&barrier);
	D3D12_CPU_DESCRIPTOR_HANDLE rtv=s->rtvHeap->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=index*s->rtvStride;s->commandList->OMSetRenderTargets(1,&rtv,FALSE,0);
	const float clear[]={0.075f,0.085f,0.105f,1};s->commandList->ClearRenderTargetView(rtv,clear,0,0);
	nk_d3d12_render(s->commandList.Get(),NK_ANTI_ALIASING_ON);
	barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PRESENT;s->commandList->ResourceBarrier(1,&barrier);s->commandList->Close();ID3D12CommandList *lists[]={s->commandList.Get()};s->queue->ExecuteCommandLists(1,lists);s->swapChain->Present(1,0);s->fenceValues[index]=s->fence->GetCompletedValue()+1;s->queue->Signal(s->fence.Get(),s->fenceValues[index]);
}

static LRESULT CALLBACK surfaceProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
	SurfaceState *s=(SurfaceState*)GetWindowLongPtr(hwnd,GWLP_USERDATA);
	if(msg==WM_NCCREATE){CREATESTRUCT *cs=(CREATESTRUCT*)lp;s=(SurfaceState*)cs->lpCreateParams;SetWindowLongPtr(hwnd,GWLP_USERDATA,(LONG_PTR)s);}
	if(msg==WM_LBUTTONDOWN) SetFocus(hwnd);
	if(s&&s->context){if(nk_d3d12_handle_event(hwnd,msg,wp,lp)) return 0;}
	switch(msg){
	case WM_CREATE:if(!initialize(s,hwnd)) return -1;SetTimer(hwnd,1,16,0);return 0;
	case WM_SIZE:if(s&&s->swapChain&&wp!=SIZE_MINIMIZED){s->width=LOWORD(lp);s->height=HIWORD(lp);for(int i=0;i<FrameCount;++i)s->targets[i].Reset();s->swapChain->ResizeBuffers(FrameCount,s->width,s->height,DXGI_FORMAT_R8G8B8A8_UNORM,0);D3D12_CPU_DESCRIPTOR_HANDLE h=s->rtvHeap->GetCPUDescriptorHandleForHeapStart();for(int i=0;i<FrameCount;++i){s->swapChain->GetBuffer(i,IID_PPV_ARGS(&s->targets[i]));s->device->CreateRenderTargetView(s->targets[i].Get(),0,h);h.ptr+=s->rtvStride;}nk_d3d12_resize(s->width,s->height);}return 0;
	case WM_TIMER:if(s&&s->initialized){nk_input_end(s->context);draw(s);render(s);nk_input_begin(s->context);}return 0;
	case WM_DESTROY:KillTimer(hwnd,1);delete s;return 0;
	case WM_ERASEBKGND:return 1;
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

void ResizeNuklearSurface(HWND surface,int width,int height){if(surface) SetWindowPos(surface,HWND_TOP,0,0,width,height,SWP_NOACTIVATE);}
void DestroyNuklearSurface(HWND surface){if(surface&&IsWindow(surface)) DestroyWindow(surface);}
