
#include "stdafx.h"
#include "debugger.h"
#include "debuggerapp.h"
#include "resource.h"
#include "prefs.h"

DebuggerApp debuggerApp;

DebuggerApp::~DebuggerApp(){
}

BOOL DebuggerApp::InitInstance(){
	if(main_frame) return TRUE;

	main_frame=new MainFrame();

	m_pMainWnd=main_frame;

	RECT rect;
	SystemParametersInfo( SPI_GETWORKAREA,0,&rect,0 );

	int x=rect.left;
	int w=rect.right-x;
	int h=240;
	int y=rect.bottom-h;

	const BOOL created=main_frame->Create( 0,"BlitzSharp Debugger",
		WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
		CRect( x,y,x+w,y+h ) );
	if(!created){
		delete main_frame;main_frame=0;return FALSE;
	}
	// The IDE owns the visible diagnostics pane. Keep the debugger host alive
	// for runtime callbacks without opening its separate debugger window.
	main_frame->ShowWindow( SW_HIDE );

	return TRUE;
}

BOOL DebuggerApp::ensureMainFrame(){
	if(main_frame && ::IsWindow(main_frame->m_hWnd)) return TRUE;
	return InitInstance();
}

int DebuggerApp::ExitInstance(){
	main_frame->DestroyWindow();
	return 0;
}

MainFrame *DebuggerApp::mainFrame(){
	return debuggerApp.main_frame;
}

Debugger * _cdecl debuggerGetDebugger( void *mod,void *env ){
	AFX_MANAGE_STATE(AfxGetStaticModuleState());
	if(!debuggerApp.ensureMainFrame()) return 0;
	debuggerApp.mainFrame()->setRuntime( mod,env );
	return debuggerApp.mainFrame();
}
