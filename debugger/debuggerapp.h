
#ifndef DEBUGGERAPP_H
#define DEBUGGERAPP_H

#include "mainframe.h"

class DebuggerApp : public CWinApp{
	MainFrame *main_frame;

public:
	DebuggerApp():main_frame(0){}
	~DebuggerApp();

	virtual BOOL InitInstance();
	virtual int ExitInstance();

	MainFrame *mainFrame();
	BOOL ensureMainFrame();
};

extern DebuggerApp debuggerApp;

#endif
