
#include "stdafx.h"
#include "resource.h"
#include "blitzide.h"
#include "mainframe.h"
#include "prefs.h"
#include "about.h"
#include "libs.h"
#include "BBRegisterDX.h"

BlitzIDE blitzIDE;

BOOL BlitzIDE::InitInstance(){

#ifdef _DEBUG
	AfxEnableMemoryTracking( true );
#endif

	AfxInitRichEdit();

	prefs.open();

	// The preference defaults to enabled. Register only for the current user;
	// this adds BlitzDX to Open With without changing the default .bb handler.
	if(prefs.registerBBFileAssociation){
		string associationError;
		if(!BBRegisterDX::Register(&associationError)){
			string message="BlitzDX could not register the .bb Open With entry: "+associationError+"\n";
			OutputDebugStringA(message.c_str());
		}
	}

	initLibs();

	mainFrame=new MainFrame();
	m_pMainWnd = mainFrame;

	mainFrame->LoadFrame( IDR_MAINFRAME );
	mainFrame->MoveWindow( CRect( prefs.win_rect ) );
	mainFrame->ShowWindow( m_nCmdShow );
	mainFrame->UpdateWindow();

	if( prefs.win_maximized ) mainFrame->ShowWindow( SW_SHOWMAXIMIZED );

	return TRUE;
}

int BlitzIDE::ExitInstance(){

	prefs.close();

	return 0;
}
