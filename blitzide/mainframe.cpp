
#include "stdafx.h"
#include "resource.h"
#include "mainframe.h"
#include "blitzide.h"
#include "libs.h"
#include "BBRegisterDX.h"
#include "SaveBB_BAK.h"
#include "nuklear_ui.h"

#include <afxcmn.h>
#include <mmsystem.h>

#include <fstream>
#include <sstream>
#include <winreg.h>

#define ID_DEVELOPER_ACCESS       45101

IMPLEMENT_DYNAMIC( MainFrame,CFrameWnd )
BEGIN_MESSAGE_MAP( MainFrame,CFrameWnd )
	ON_WM_CREATE()
	ON_WM_CLOSE()
	ON_WM_DESTROY()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_ACTIVATE()
	ON_MESSAGE( WM_NUKLEAR_CLOSE_RESPONSE,OnNuklearCloseResponse )
	ON_MESSAGE( WM_NUKLEAR_PUBLISH_RESPONSE,OnNuklearPublishResponse )
	ON_MESSAGE( WM_NUKLEAR_LAYOUT_SYNC,OnNuklearLayoutSync )
	ON_MESSAGE( WM_NUKLEAR_TAB_SELECT,OnNuklearTabSelect )
	ON_WM_COPYDATA()

	ON_COMMAND( ID_NEW,fileNew )
	ON_COMMAND( ID_OPEN,fileOpen )
	ON_COMMAND( ID_SAVE,fileSave )
	ON_COMMAND( ID_SAVEAS,fileSaveAs )
	ON_COMMAND( ID_SAVEALL,fileSaveAll )
	ON_COMMAND( ID_PRINT,filePrint )
	ON_COMMAND( ID_CLOSE,fileClose )
	ON_COMMAND( ID_CLOSEALL,fileCloseAll )
	ON_COMMAND( ID_EXIT,fileExit )
	ON_COMMAND_RANGE( 333,343,fileRecent )
	ON_COMMAND( ID_CUT,editCut )
	ON_COMMAND( ID_COPY,editCopy )
	ON_COMMAND( ID_PASTE,editPaste )
	ON_COMMAND( ID_SELECTALL,editSelectAll )
	ON_COMMAND( ID_FIND,editFind )
	ON_COMMAND( ID_FINDNEXT,editFindNext )
	ON_COMMAND( ID_REPLACE,editReplace )
	ON_COMMAND( ID_CTRLTAB,ctrlTab )
	ON_COMMAND( ID_CTRLSHIFTTAB,ctrlShiftTab )
	ON_COMMAND( ID_ESCAPE,escape )
	ON_COMMAND( ID_QUICKHELP,quick_Help )

	ON_COMMAND( ID_EXECUTE,programExecute )
	ON_COMMAND( ID_REEXECUTE,programReExecute )
	ON_COMMAND( ID_COMPILE,programCompile )
	ON_COMMAND( ID_PUBLISH,programPublish )
	ON_COMMAND( ID_COMMANDLINE,programCommandLine )
	ON_COMMAND( ID_DEBUG,programDebug )

	ON_COMMAND( ID_HOME,helpHome )
	ON_COMMAND( ID_AUTODOC,helpAutodoc )
	ON_COMMAND( ID_HELP_CREDITS,helpCredits )
	ON_COMMAND( ID_HELP_LANGUAGE,helpLanguage )
	ON_COMMAND( ID_HELP_COMMANDS,helpCommands )
	ON_COMMAND( ID_BACK,helpBack )
	ON_COMMAND( ID_FORWARD,helpForward )
	ON_COMMAND( ID_ABOUT,helpAbout )
	ON_COMMAND( ID_DEVELOPER_ACCESS,helpAbout )
	ON_COMMAND( ID_CHANGE_RENDERER,settingsChangeRenderer )
	ON_COMMAND( ID_BLITZIDE_SETTINGS,settingsBlitzIDE )

	ON_UPDATE_COMMAND_UI( ID_NEW,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_OPEN,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_SAVE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_SAVEAS,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_SAVEALL,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_PRINT,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_CLOSE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_CLOSEALL,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_CUT,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_COPY,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_PASTE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_SELECTALL,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_FIND,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_FINDNEXT,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_REPLACE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_EXECUTE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_REEXECUTE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_COMPILE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_PUBLISH,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_COMMANDLINE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_DEBUG,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_HOME,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_BACK,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_FORWARD,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_ESCAPE,updateCmdUI )
	ON_UPDATE_COMMAND_UI( ID_QUICKHELP,updateCmdUI )
	ON_UPDATE_COMMAND_UI_RANGE( 333,343,updateCmdUIRange )
END_MESSAGE_MAP()

enum{
	TAB_INVALID,TAB_EDITOR,TAB_HTMLHELP,TAB_DEBUGLOG
};

static CImageList gxIdeToolbarImages;
static SIZE gxIdeToolbarImageSize={0,0};
static SIZE gxIdeToolbarButtonSize={0,0};

static const char *gxNavigatorButtonText(UINT command){
	switch(command){
	case ID_NEW: return "New";
	case ID_OPEN: return "Open";
	case ID_SAVE: return "Save";
	case ID_CLOSE: return "Close";
	case ID_CUT: return "Cut";
	case ID_COPY: return "Copy";
	case ID_PASTE: return "Paste";
	case ID_FIND: return "Find";
	case ID_EXECUTE: return "Run";
	case ID_HOME: return "Home";
	case ID_BACK: return "Back";
	case ID_FORWARD: return "Forward";
	default: return "";
	}
}

static string getFile( const string &f ){
	int n;
	string t=f;
	n=t.rfind( '/' );if( n!=string::npos ) t=t.substr(n+1);
	n=t.rfind( '\\' );if( n!=string::npos ) t=t.substr(n+1);
	return t;
}

static string getPath( const string &f ){
	int n;
	string t=f;
	n=t.rfind( '/' );if( n!=string::npos ) t=t.substr(0,n );
	n=t.rfind( '\\' );if( n!=string::npos ) t=t.substr(0,n);
	return t;
}


// -----------------------------------------------------------------------------
// IDE-only seasonal notices and developer diagnostics.
// These dialogs live in blitzide.exe and are not linked into game runtimes.
// The password is a convenience gate, not a security boundary: a hardcoded
// password can be recovered from the executable by someone with access to it.
// -----------------------------------------------------------------------------
static const char *GX_DEV_REGISTRY_KEY="Software\\BlitzDX\\BlitzIDE\\DeveloperAccess";
static const char *GX_DEV_PASSWORD="Turkmenistan2000_MFC";

static bool gxReadRegistryValue(const char *name,DWORD type,void *value,DWORD size){
    HKEY key=0;
    if(RegOpenKeyExA(HKEY_CURRENT_USER,GX_DEV_REGISTRY_KEY,0,KEY_QUERY_VALUE,&key)!=ERROR_SUCCESS) return false;
    DWORD actualType=0,actualSize=size;
    LONG result=RegQueryValueExA(key,name,0,&actualType,(BYTE*)value,&actualSize);
    RegCloseKey(key);
    return result==ERROR_SUCCESS && actualType==type && actualSize==size;
}

static void gxWriteRegistryValue(const char *name,DWORD type,const void *value,DWORD size){
    HKEY key=0; DWORD disposition=0;
    if(RegCreateKeyExA(HKEY_CURRENT_USER,GX_DEV_REGISTRY_KEY,0,0,0,KEY_SET_VALUE,0,&key,&disposition)!=ERROR_SUCCESS) return;
    RegSetValueExA(key,name,0,type,(const BYTE*)value,size);
    RegCloseKey(key);
}

static DWORD gxReadDword(const char *name,DWORD fallback){
    DWORD value=fallback;
    gxReadRegistryValue(name,REG_DWORD,&value,sizeof(value));
    return value;
}

static void gxWriteDword(const char *name,DWORD value){
    gxWriteRegistryValue(name,REG_DWORD,&value,sizeof(value));
}

static ULONGLONG gxUtcClockSeconds(){
    FILETIME fileTime;
    GetSystemTimeAsFileTime(&fileTime);
    ULARGE_INTEGER ticks;
    ticks.LowPart=fileTime.dwLowDateTime;
    ticks.HighPart=fileTime.dwHighDateTime;
    return ticks.QuadPart/10000000ULL;
}

static ULONGLONG gxReadQword(const char *name,ULONGLONG fallback){
    ULONGLONG value=fallback;
    gxReadRegistryValue(name,REG_QWORD,&value,sizeof(value));
    return value;
}

static void gxWriteQword(const char *name,ULONGLONG value){
    gxWriteRegistryValue(name,REG_QWORD,&value,sizeof(value));
}

MainFrame::MainFrame():exit_flag(false),nuklearSurface(0),consolePane(0),nuklearMenuPopup(false),compilerBusy(false),nuklearAlertOpen(false),closeConfirmOpen(false),pendingExit(false),pendingCloseAll(false),publishConfirmOpen(false),closeConfirmIndex(-1){
}

int MainFrame::nuklearTabCount()const{
	return tabber.size();
}
int MainFrame::nuklearCurrentTab()const{
	return tabber.getCurrent();
}
bool MainFrame::nuklearCurrentIsEditor()const{return const_cast<MainFrame*>(this)->getEditor()!=0;}
string MainFrame::nuklearTabText(int index)const{
	return tabber.getTabText(index);
}
string MainFrame::nuklearCurrentText(){
	Editor *editor=getEditor();
	return editor ? editor->getPlainText() : string();
}
void MainFrame::nuklearSetText(const string &text,int cursor){
	Editor *editor=getEditor();
	if(editor) editor->setPlainText(text,cursor,cursor,cursor);
}
void MainFrame::nuklearSetSelection(int cursor,int selectionStart,int selectionEnd){Editor *editor=getEditor();if(editor)editor->setTextSelection(cursor,selectionStart,selectionEnd);}
int MainFrame::nuklearTextCursor(){Editor *editor=getEditor();return editor?editor->getTextCursor():0;}
void MainFrame::nuklearTextSelection(int &start,int &end){Editor *editor=getEditor();if(editor)editor->getTextSelection(start,end);else start=end=0;}
string MainFrame::nuklearFindText(){Editor *editor=getEditor();return editor?editor->getFindText():string();}
string MainFrame::nuklearReplaceText(){Editor *editor=getEditor();return editor?editor->getReplaceText():string();}
bool MainFrame::nuklearPerformFind(const string &text,bool matchCase,bool wholeWord,bool pointCursor){Editor *editor=getEditor();if(!editor)return false;bool found=editor->performFind(text,matchCase,wholeWord,pointCursor,true,false);if(found){int a=0,b=0;editor->getTextSelection(a,b);nuklearSetSelection(b,a,b);syncNuklearPane();}return found;}
bool MainFrame::nuklearPerformReplace(const string &text,const string &replacement,bool matchCase,bool wholeWord,bool pointCursor){Editor *editor=getEditor();if(!editor)return false;bool replaced=editor->performReplaceNext(text,replacement,matchCase,wholeWord,pointCursor,false);if(replaced){int a=0,b=0;editor->getTextSelection(a,b);nuklearSetSelection(b,a,b);syncNuklearPane();}return replaced;}
void MainFrame::nuklearApplyRenderer(const string &){prefs.renderer="directx12";prefs.rendererExplicit=true;WINDOWPLACEMENT wp={sizeof(wp)};if(GetWindowPlacement(&wp)){prefs.win_rect=wp.rcNormalPosition;prefs.win_maximized=(wp.showCmd==SW_SHOWMAXIMIZED);}prefs.close();}
void MainFrame::nuklearApplyCommandLine(const string &commandLine){prefs.cmd_line=commandLine;prefs.close();}
void MainFrame::setNuklearOperationStatus(const string &status){operationStatus=status;}
void MainFrame::showNuklearAlert(const string &title,const string &message){alertTitle=title;alertMessage=message;nuklearAlertOpen=true;}
bool MainFrame::nuklearAlertPending()const{return nuklearAlertOpen;}
string MainFrame::nuklearAlertTitle()const{return alertTitle;}
string MainFrame::nuklearAlertMessage()const{return alertMessage;}
void MainFrame::clearNuklearAlert(){nuklearAlertOpen=false;alertTitle.clear();alertMessage.clear();}
bool MainFrame::nuklearCloseConfirmationPending()const{return closeConfirmOpen;}
string MainFrame::nuklearCloseConfirmationText()const{Editor *editor=const_cast<MainFrame*>(this)->getEditor(closeConfirmIndex);return editor?"Save changes to "+getFile(editor->getName())+" before closing?":"Save changes before closing?";}
void MainFrame::resolveNuklearCloseConfirmation(int response){
	if(!closeConfirmOpen)return;
	int target=closeConfirmIndex;bool closeAll=pendingCloseAll,exitAfter=pendingExit;
	closeConfirmOpen=false;closeConfirmIndex=-1;pendingCloseAll=false;
	if(response==0){pendingExit=false;return;}
	if(response==1&&!save(target)){pendingExit=false;return;}
	closeNow(target);
	if(exitAfter){pendingExit=true;PostMessage(WM_CLOSE);}
	else if(closeAll)fileCloseAll();
}
LRESULT MainFrame::OnNuklearCloseResponse(WPARAM response,LPARAM){resolveNuklearCloseConfirmation((int)response);return 0;}
bool MainFrame::nuklearPublishConfirmationPending()const{return publishConfirmOpen;}
LRESULT MainFrame::OnNuklearPublishResponse(WPARAM response,LPARAM){publishConfirmOpen=false;if(response)build(false,true);return 0;}
bool MainFrame::nuklearDeveloperLogin(const string &password,string &errorMessage){
	ULONGLONG now=gxUtcClockSeconds(),lockoutUntil=gxReadQword("LockoutUntilUtc",0);
	if(lockoutUntil>now){char message[160];sprintf(message,"Access is locked for about %I64u more hour(s).",(lockoutUntil-now+3599ULL)/3600ULL);errorMessage=message;return false;}
	if(lockoutUntil)gxWriteQword("LockoutUntilUtc",0);
	if(password==GX_DEV_PASSWORD){gxWriteDword("FailedAttempts",0);gxWriteQword("LockoutUntilUtc",0);errorMessage.clear();return true;}
	DWORD failures=gxReadDword("FailedAttempts",0)+1;
	if(failures>=3){gxWriteDword("FailedAttempts",0);gxWriteQword("LockoutUntilUtc",now+86400ULL);errorMessage="Three incorrect attempts. Developer access is locked for 24 hours.";return false;}
	gxWriteDword("FailedAttempts",failures);errorMessage="Incorrect access code.";return false;
}
string MainFrame::nuklearStatus(){if(!operationStatus.empty())return operationStatus;Editor *editor=getEditor();if(!editor)return getHelp()?"BlitzDX Help":"Ready";int row,col;editor->getCursor(&row,&col);char status[96];sprintf(status,"Line %d, Column %d%s",row+1,col+1,editor->getModified()?"  Modified":"");return status;}
int MainFrame::nuklearConsoleCount()const{return (int)consoleEntries.size();}
NuklearConsoleEntry MainFrame::nuklearConsoleEntry(int index)const{return index>=0&&index<(int)consoleEntries.size()?consoleEntries[index]:NuklearConsoleEntry();}
void MainFrame::addNuklearConsoleEntry(bool warning,const string &summary,const string &details,const string &file,int line,int column){NuklearConsoleEntry entry;entry.warning=warning;entry.summary=summary;entry.details=details;entry.file=file;entry.line=line;entry.column=column;consoleEntries.push_back(entry);if(consoleEntries.size()>500)consoleEntries.erase(consoleEntries.begin());if(nuklearSurface)::InvalidateRect(nuklearSurface,0,FALSE);if(consolePane)::InvalidateRect(consolePane,0,FALSE);}
void MainFrame::clearNuklearConsole(){consoleEntries.clear();if(nuklearSurface)::InvalidateRect(nuklearSurface,0,FALSE);if(consolePane)::InvalidateRect(consolePane,0,FALSE);}
void MainFrame::refreshNuklearConsole(){if(nuklearSurface)::InvalidateRect(nuklearSurface,0,FALSE);if(consolePane)::InvalidateRect(consolePane,0,FALSE);}
bool MainFrame::openNuklearProjectFile(const string &file){return open(file);}
bool MainFrame::runNuklearGeneratedProgram(const string &file){
	if(compilerBusy){setNuklearOperationStatus("Compiler is already busy");return false;}
	DWORD attributes=GetFileAttributesA(file.c_str());
	if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&FILE_ATTRIBUTE_DIRECTORY)){showNuklearAlert("Scene Build","The generated scene source file could not be found.");return false;}
	prefs.prg_lastbuild=file;
	string options=" ";if(prefs.prg_debug)options+="-d ";
	return compile(blitzCompilerPath()+" -q "+options+"\""+file+"\" "+prefs.cmd_line);
}
void MainFrame::saveNuklearFiles(){fileSaveAll();}
void MainFrame::openNuklearConsoleLocation(int index){
	NuklearConsoleEntry entry=nuklearConsoleEntry(index);
	if(entry.file.empty()||entry.line<1)return;

	Editor *editor=getEditor();
	const size_t slash=entry.file.find_last_of("\\/");
	const char *base=entry.file.c_str()+(slash==string::npos?0:slash+1);
	// Unsaved source is compiled through the IDE's temporary tmp.bb file. Keep
	// the diagnostic attached to the editor that produced it instead of trying
	// to open that short-lived file as a second document.
	bool useCurrentEditor=_stricmp(base,"tmp.bb")==0&&editor!=0;
	if(!useCurrentEditor){
		DWORD attributes=GetFileAttributesA(entry.file.c_str());
		if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&FILE_ATTRIBUTE_DIRECTORY))return;
		if(!editor||_stricmp(editor->getName().c_str(),entry.file.c_str())!=0){
			if(!open(entry.file))return;
			editor=getEditor();
		}
	}
	if(!editor)return;

	string text=nuklearCurrentText();
	size_t start=0;
	for(int row=1;row<entry.line&&start<text.size();++row){
		size_t next=text.find('\n',start);
		if(next==string::npos){start=text.size();break;}
		start=next+1;
	}
	size_t end=text.find('\n',start);
	if(end==string::npos)end=text.size();
	if(end>start&&text[end-1]=='\r')--end;
	int lineStart=(int)min(start,text.size());
	int lineEnd=(int)min(end,text.size());
	int cursor=min(lineEnd,lineStart+max(0,entry.column-1));
	editor->setTextSelection(cursor,lineStart,lineEnd);
	int currentTab=nuklearCurrentTab();
	if(currentTab>=0&&currentTab<nuklearTabCount())nuklearSelectTab(currentTab);
}
BOOL MainFrame::OnCopyData(CWnd *,COPYDATASTRUCT *data){struct RuntimeDiagnostic{char message[2048];char file[MAX_PATH];int line,column;};if(!data||data->dwData!=0x42445831||!data->lpData||data->cbData<sizeof(RuntimeDiagnostic))return FALSE;RuntimeDiagnostic *report=(RuntimeDiagnostic*)data->lpData;string detail(report->message);bool warning=detail.find("Warning")!=string::npos||detail.find("warning")!=string::npos;string summary=detail.find("Memory Access Violation")!=string::npos||detail.find("Access Violation")!=string::npos?"Memory access violation":warning?"Runtime warning":"Runtime error";addNuklearConsoleEntry(warning,summary,detail,report->file,report->line,report->column);return TRUE;}
void MainFrame::nuklearSelectTab(int index){
	tabber.setCurrent(index);
	syncNuklearPane();
}

void MainFrame::syncNuklearPane(){
	if(!GetSafeHwnd()) return;
	// Keep the original MFC interface available if the D3D12/Nuklear surface
	// could not be created. In that case the help/editor views stay hosted by
	// the tab control and the native menu and toolbar remain usable.
	if(!nuklearSurface){
		if(consolePane) ResizeNuklearConsolePane(consolePane,0,0,0,false);
		tabber.ShowWindow(SW_SHOW);
		return;
	}
	CRect r;GetClientRect(&r);int top=82;int consoleHeight=min(190,max(130,r.Height()/3));int paneBottom=max(top,r.Height()-consoleHeight);HtmlHelp *activeHelp=getHelp();bool compactHelp=activeHelp!=0&&!nuklearMenuPopup;
	for(map<CWnd*,HtmlHelp*>::iterator it=helps.begin();it!=helps.end();++it) if(it->second!=activeHelp) it->second->ShowWindow(SW_HIDE);
	if(activeHelp&&nuklearMenuPopup){
		// Keep the embedded browser untouched while a menu/dialog is open.
		// The full-size Nuklear surface covers it until the popup closes.
		if(nuklearSurface){SetNuklearCompactChrome(nuklearSurface,false);ResizeNuklearSurface(nuklearSurface,r.Width(),r.Height());}
		if(consolePane)ResizeNuklearConsolePane(consolePane,paneBottom,r.Width(),consoleHeight,false);
		return;
	}
	if(activeHelp){
		HtmlHelp *help=activeHelp;
		if(help->GetParent()!=this) help->SetParent(this);
		CRect helpRect,targetRect(0,top,r.Width(),max(top,paneBottom));
		help->GetWindowRect(&helpRect);ScreenToClient(&helpRect);
		if(helpRect.left!=targetRect.left||helpRect.top!=targetRect.top||helpRect.right!=targetRect.right||helpRect.bottom!=targetRect.bottom) help->MoveWindow(&targetRect);
		if(!help->IsWindowVisible()) help->ShowWindow(SW_SHOW);
		// Keep the D3D12 swap chain at the frame's full size. Shrinking it for
		// Help and expanding it for menus can leave the viewport out of sync.
		if(nuklearSurface){SetNuklearCompactChrome(nuklearSurface,compactHelp);ResizeNuklearSurface(nuklearSurface,r.Width(),r.Height());}
		if(consolePane){ResizeNuklearConsolePane(consolePane,paneBottom,r.Width(),consoleHeight,compactHelp);}
		if(compactHelp){help->SetWindowPos(&CWnd::wndTop,0,top,r.Width(),max(0,paneBottom-top),SWP_NOACTIVATE);if(consolePane)::SetWindowPos(consolePane,HWND_TOP,0,paneBottom,r.Width(),consoleHeight,SWP_NOACTIVATE);}
	}else{
		if(consolePane)ResizeNuklearConsolePane(consolePane,0,r.Width(),0,false);
		if(nuklearSurface){SetNuklearCompactChrome(nuklearSurface,false);ResizeNuklearSurface(nuklearSurface,r.Width(),r.Height());}
	}
}

void MainFrame::setNuklearMenuPopup(bool open){
	if(nuklearMenuPopup==open) return;
	nuklearMenuPopup=open;
	// Menu state is updated from inside the D3D12 surface's render callback.
	// Resize/reparent native child windows after that callback has returned.
	PostMessage(WM_NUKLEAR_LAYOUT_SYNC);
}

LRESULT MainFrame::OnNuklearLayoutSync(WPARAM,LPARAM){
	if(nuklearMenuPopup){
		if(nuklearSurface){
			SetNuklearCompactChrome(nuklearSurface,false);
			::SetWindowPos(nuklearSurface,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
		}
		if(consolePane)::SetWindowPos(consolePane,HWND_BOTTOM,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_HIDEWINDOW);
		return 0;
	}
	syncNuklearPane();
	return 0;
}
LRESULT MainFrame::OnNuklearTabSelect(WPARAM index,LPARAM){nuklearSelectTab((int)index);return 0;}

int MainFrame::OnCreate( LPCREATESTRUCT lpCreateStruct ){
	CFrameWnd::OnCreate( lpCreateStruct );
	ModifyStyle(0,WS_CLIPCHILDREN);

	static UINT toolbuts[]={ 
		ID_NEW,ID_OPEN,ID_SAVE,ID_CLOSE,ID_SEPARATOR,
		ID_CUT,ID_COPY,ID_PASTE,ID_SEPARATOR,
		ID_FIND,ID_SEPARATOR,
		ID_EXECUTE,ID_SEPARATOR,
		ID_HOME,ID_BACK,ID_FORWARD };
	static int toolcnt=sizeof(toolbuts)/sizeof(UINT);

	if( gxIdeToolbarImages.GetSafeHandle()==0 ){
		BITMAP bm;
		string t=prefs.homeDir+"/cfg/ide_toolbar.bmp";
		CBitmap toolbarBitmap;
		toolbarBitmap.Attach((HBITMAP)LoadImage( 0,t.c_str(),IMAGE_BITMAP,0,0,LR_LOADFROMFILE ));
		if( !toolbarBitmap.GetSafeHandle() ){
			// The toolbar strip is optional. Continue with labeled text buttons
			// when a package does not include cfg/ide_toolbar.bmp.
			prefs.navigatorUseIcons=false;
		}else{
			GetObject( toolbarBitmap.GetSafeHandle(),sizeof(bm),&bm );
			int n=0;
			for( int k=0;k<toolcnt;++k ) if( toolbuts[k]!=ID_SEPARATOR ) ++n;
			gxIdeToolbarImageSize.cx=bm.bmWidth/n;gxIdeToolbarImageSize.cy=bm.bmHeight;
			gxIdeToolbarButtonSize.cx=gxIdeToolbarImageSize.cx+7;
			gxIdeToolbarButtonSize.cy=gxIdeToolbarImageSize.cy+6;
			if( !gxIdeToolbarImages.Create(gxIdeToolbarImageSize.cx,gxIdeToolbarImageSize.cy,ILC_COLOR24|ILC_MASK,n,0) ||
				gxIdeToolbarImages.Add(&toolbarBitmap,RGB(255,0,255))<0 ){
				gxIdeToolbarImages.DeleteImageList();
				prefs.navigatorUseIcons=false;
			}
		}
	}
	toolBar.CreateEx( this,TBSTYLE_FLAT,WS_CHILD|WS_VISIBLE|CBRS_TOP|CBRS_TOOLTIPS );
	toolBar.SetButtons( toolbuts,toolcnt );
	applyNavigatorToolbarStyle();

	int style;
	style=WS_CHILD|WS_VISIBLE|CBRS_ALIGN_BOTTOM;
	statusBar.CreateEx( this,0,style );
	UINT IDS[]={ ID_STATUSTEXT,ID_COLROWTEXT };
	statusBar.SetIndicators( IDS,2 );
	statusBar.SetPaneInfo( 0,ID_STATUSTEXT,SBPS_NOBORDERS|SBPS_STRETCH,0 );
	statusBar.SetPaneInfo( 1,ID_COLROWTEXT,0,128 );
	statusBar.SetPaneText( 0,"" );statusBar.SetPaneText( 1,"" );

	tabber.Create( WS_VISIBLE|WS_CHILD|TCS_HOTTRACK,CRect( 0,0,0,0 ),this,1 );
	tabber.SetFont( &prefs.tabsFont );
	tabber.setListener( this );

	prefs.win_notoolbar=!prefs.win_notoolbar;
	escape();

	//create recent file list
	CMenu menu;
	menu.CreatePopupMenu();
	for( int k=0;k<prefs.recentFiles.size();++k ){
		menu.InsertMenu( k,MF_BYPOSITION|MF_ENABLED,333+k,prefs.recentFiles[k].c_str() );
	}
	CMenu *file=GetMenu()->GetSubMenu( 0 );
	file->InsertMenu( 12,MF_BYPOSITION|MF_ENABLED|MF_POPUP,(UINT)menu.m_hMenu,"&Recent Files" );
	menu.Detach();

	trackmem( true );

	if( blitzIDE.m_lpCmdLine[0] ){
		string t=string( blitzIDE.m_lpCmdLine );
		if( t[0]=='\"' ) t=t.substr( 1,t.size()-2 );
		open( t );
	}else{
		SetCurrentDirectory( (prefs.homeDir+"/samples").c_str() );
	}
	// The editor opens on the permanent Viewport workspace. Help remains
	// available from the Help menu instead of occupying the first document tab.

	nuklearSurface=CreateNuklearSurface(GetSafeHwnd(),this);
	if(nuklearSurface){
		consolePane=CreateNuklearConsolePane(GetSafeHwnd(),this);
		SetPropW(GetSafeHwnd(),L"BlitzDXNuklearConsole",(HANDLE)1);
		SetMenu(0);
		DrawMenuBar();
		toolBar.ShowWindow(SW_HIDE);
		statusBar.ShowWindow(SW_HIDE);
		tabber.ShowWindow(SW_HIDE);
	}else{
		OutputDebugStringA("BlitzDX IDE: D3D12 UI initialization failed; retaining the native MFC interface.\n");
	}
	syncNuklearPane();

	// Seasonal notices are IDE-only and run after the main window is initialized.

	return 0;
}

void MainFrame::OnDestroy(){
	RemovePropW(GetSafeHwnd(),L"BlitzDXNuklearConsole");
	if(consolePane){::DestroyWindow(consolePane);consolePane=0;}
	if(nuklearSurface){DestroyNuklearSurface(nuklearSurface);nuklearSurface=0;}
	trackmem( false );
	WINDOWPLACEMENT wp={sizeof(wp)};
	if( GetWindowPlacement( &wp ) ){
		prefs.win_rect=wp.rcNormalPosition;
		if( wp.showCmd==SW_SHOWMAXIMIZED ){
			prefs.win_maximized=true;
		}else{
			prefs.win_maximized=false;
		}
	}
}

void MainFrame::setTitle( const string &s ){
#ifdef PRO
	SetWindowText( ("Blitz3D - "+s ).c_str() );
	return;
#else
	SetWindowText( ("Blitz2D - "+s ).c_str() );
	return;
#endif
}

void MainFrame::OnClose(){
	if(closeConfirmOpen)return;
	pendingExit=true;
	bool exit_flag=true;
	for( int k=tabber.size()-1;k>=0;--k ){
		exit_flag=close( k );
		if( !exit_flag ) break;
	}
	if( exit_flag ){pendingExit=false;DestroyWindow();}
}

BOOL MainFrame::OnEraseBkgnd( CDC *dc ){
	CRect r;GetClientRect(&r);dc->FillSolidRect(&r,RGB(30,34,42));return TRUE;
}

void MainFrame::OnSize( UINT type,int sw,int sh ){
	CFrameWnd::OnSize( type,sw,sh );

	CRect r,t;GetClientRect( &r );
	int x=r.left,y=r.top,w=r.Width(),h=r.Height();

	if( !prefs.win_notoolbar ){
		statusBar.GetWindowRect( &t );h-=t.Height();
		toolBar.GetWindowRect( &t );y+=t.Height();h-=t.Height();
	}

	tabber.MoveWindow( x,y,w,h );
	syncNuklearPane();
}

static char *bbFilter=

"BlitzSharp files (.bb)|*.bb|"

#ifdef PRO
"Image files (.bmp,.jpg,.png,.tga,.iff,.pcx)|*.bmp;*.jpg;*.png;*.tga;*.iff;*.pcx|"
"Audio files (.wav,.mid,.mod,.mp3,.s3m,.xm,.it,.rmi,.sgt)|*.wav;*.mid;*.mod;*.mp3;*.s3m;*.xm;*.it;*.rmi;*.sgt|"
"3D Mesh files (.x,.3ds,.md2)|*.x;*.3ds;*.md2|"
#endif

"All files|*.*||";

Editor *MainFrame::getEditor(){
	return getEditor( tabber.getCurrent() );
}

Editor *MainFrame::getEditor( int n ){
	map<CWnd*,Editor*>::iterator it=editors.find( tabber.getTabWnd( n ) );
	return it==editors.end() ? 0 : it->second;
}

HtmlHelp *MainFrame::getHelp( int n ){
	map<CWnd*,HtmlHelp*>::iterator it=helps.find( tabber.getTabWnd( n ) );
	return it==helps.end() ? 0 : it->second;
}

HtmlHelp *MainFrame::getHelp(){
	return getHelp( tabber.getCurrent() );
}

HtmlHelp *MainFrame::findHelp(){
	int n;
	HtmlHelp *h;
	for( n=0;n<tabber.size();++n ){
		if( h=getHelp( n ) ) break;
	}
	if( n==tabber.size() ){
		h=new HtmlHelp( this );
		h->Create( 0,"Help",WS_CHILD|WS_BORDER,CRect( 0,0,0,0 ),&tabber,1 );
		helps[h]=h;
		tabber.insert( n,h,"Help" );
	}
	tabber.setCurrent( n );
	return h;
}

void MainFrame::cursorMoved( Editor *editor ){
	if( editor!=getEditor() ) return;
	int row,col;
	editor->getCursor( &row,&col );
	char mod=editor->getModified() ? '*' : ' ';
	char str[64];sprintf( str,"Row:%i Col:%i %c",row,col,mod );
	statusBar.SetPaneText( 1,str );
}

void MainFrame::currentSet( Tabber *tabber,int index ){
	if( Editor *e=getEditor() ){
		string t=e->getName();
		if( !t.size() ) t="<untitled>";
		setTitle( t );
		cursorMoved( e );
	}else if( HtmlHelp *h=getHelp() ){
		setTitle( h->getTitle() );
		statusBar.SetPaneText( 1,"" );
	}else{
		setTitle( "no file" );
		statusBar.SetPaneText( 1,"" );
	}
	syncNuklearPane();
}

void MainFrame::helpOpen( HtmlHelp *help,const string &file ){
	open( file );
}

void MainFrame::helpTitleChange( HtmlHelp *help,const string &title ){
	if( HtmlHelp *h=getHelp() ) setTitle( h->getTitle() );
}

void MainFrame::insertRecent( const string &file ){
	// The modern UI removes the native menu, but recent files still need to
	// update in preferences when a diagnostic opens a source file.
	CMenu *list=0;
	if(CMenu *mainMenu=GetMenu()){
		if(CMenu *fileMenu=mainMenu->GetSubMenu(0)) list=fileMenu->GetSubMenu(12);
	}
	vector<string> &f=prefs.recentFiles;
	vector<string>::iterator it;
	for(it=f.begin();it!=f.end();++it){
		if(tolower(*it)==tolower(file)) break;
	}
	if(it!=f.end()){
		string recent=*it;
		f.erase(it);
		f.insert(f.begin(),recent);
	}else{
		if(f.size()>=10){
			f.pop_back();
			if(list&&list->GetMenuItemCount()>9) list->RemoveMenu(9,MF_BYPOSITION);
		}
		f.insert(f.begin(),file);
		if(list) list->InsertMenu(0,MF_BYPOSITION|MF_ENABLED,333,file.c_str());
	}
	if(list){
		for(int k=0;k<(int)f.size();++k) list->ModifyMenu(k,MF_BYPOSITION|MF_ENABLED,333+k,f[k].c_str());
	}
}

void MainFrame::newed( const string &t ){

	CRect r( 0,0,0,0 );

	Editor *e=new Editor( this );
	e->Create( 0,"Editor",WS_CHILD,r,&tabber,1 );
	e->setName( t );
	editors[e]=e;
	int n=tabber.size();
	string s=t.size() ? getFile( t ) : "<untitled>";
	tabber.insert( n,e,s.c_str() );
	tabber.setCurrent( n );
}

bool MainFrame::open( const string &f ){

	string file=f,filter="*.bb";

	int n=f.find( "*." );
	if( n!=string::npos ){
		file=f.substr( 0,n );
		filter=f.substr( n );
	}

	int attr=GetFileAttributes( file.c_str() );if( attr==-1 ) attr=0;
	if( !file.size() || (attr & FILE_ATTRIBUTE_DIRECTORY) ){

		int n=OFN_NOCHANGEDIR|OFN_FILEMUSTEXIST;
		CFileDialog fd( true,"bb",filter.c_str(),n,bbFilter );
		char *i_dir=strdup( file.c_str() );
		fd.m_ofn.lpstrInitialDir=i_dir;
		fd.m_ofn.lpstrTitle="Open BlitzSharp File...";
		int nn=fd.DoModal();free( i_dir );
		if( nn==IDCANCEL ) return false;

		file=fd.GetPathName();

	}else{

		char buff[MAX_PATH],*p;
		if( GetFullPathName( file.c_str(),MAX_PATH,buff,&p ) ) file=buff;
		else file=f;
	}

	if( isMediaFile( tolower( file ) ) ){
		string t=prefs.homeDir+"/bin/mediaview.exe";
		if( (int)ShellExecute( ::GetDesktopWindow(),0,t.c_str(),file.c_str(),0,SW_SHOW )>32 ){
		}
		return false;
	}

	//is file already open?
	int k;
	for( k=0;k<tabber.size();++k ){
		if( Editor *e=getEditor( k ) ){
			if( tolower( e->getName() )==tolower( file ) ){
				tabber.setCurrent( k );
				return true;
			}
		}
	}
	//open new file
	ifstream in( file.c_str() );
	if( !in.good() ){
		string e="Error reading file \""+f+"\"";
		showNuklearAlert("File error",e);
		return false;
	}
	newed( file );
	tabber.UpdateWindow();
	Editor *e=getEditor();
	e->setText( in );
	e->setName( file );
	e->setModified( false );
	insertRecent( file );
	cursorMoved( e );
	return true;
}

bool MainFrame::close( int n ){
	if( Editor *e=getEditor( n ) ){
		if( e->getModified() ){
			tabber.setCurrent( n );
			closeConfirmOpen=true;closeConfirmIndex=n;return false;
		}
	}else if( HtmlHelp *h=getHelp( n ) ){
	}
	closeNow(n);
	return true;
}

void MainFrame::closeNow(int n){
	if(Editor *e=getEditor(n)){tabber.remove(n);e->DestroyWindow();editors.erase(e);delete e;}
	else if(HtmlHelp *h=getHelp(n)){tabber.remove(n);h->DestroyWindow();helps.erase(h);delete h;}
}

bool MainFrame::save( int n ){

	Editor *e=getEditor( n );
	if( !e ) return true;
	string t=e->getName();
	if( !t.size() ){
		tabber.setCurrent( n );
		int df=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|OFN_HIDEREADONLY|OFN_EXPLORER|OFN_OVERWRITEPROMPT;
		CFileDialog fd( false,"bb","*.bb",df,bbFilter );
		fd.m_ofn.lpstrTitle="Save BlitzSharp program as...";
		if( fd.DoModal()==IDCANCEL ) return false;
		t=fd.GetPathName();
		tabber.setTabText( n,getFile( t ) );
		e->setName( t );
		insertRecent( t );
	}
	// Create the existing numbered .bb_bak backups unless direct saving is enabled.
	if( !prefs.saveDirectToBB ){
		SaveBB_BAK::CreateBackups( t,prefs.edit_backup );
	}
	int om=ios_base::binary|ios_base::out|ios_base::trunc;
	ofstream out( t.c_str(),om );
	if( !out.good() ){
		string e="Error writing file \""+t+"\"";
		showNuklearAlert("File error",e);
		return false;
	}
	e->getText( out );
	out.close();
	e->setModified( false );
	cursorMoved( e );
	return true;
}

void MainFrame::fileNew(){
	newed( "" );
}

void MainFrame::fileOpen(){
	open( "" );
}

void MainFrame::fileSave(){
	save( tabber.getCurrent() );
}

void MainFrame::fileSaveAs(){
	if( Editor *e=getEditor() ){
		string t=e->getName();
		e->setName( "" );
		if( !save( tabber.getCurrent() ) ) e->setName( t );
		currentSet( &tabber,tabber.getCurrent() );
	}
}

void MainFrame::fileSaveAll(){
	for( int k=tabber.size()-1;k>=0;--k ){
		if( !save( k ) ) return;
	}
}

void MainFrame::filePrint(){
	if( Editor *e=getEditor() ) e->print();
}

void MainFrame::fileClose(){
	close( tabber.getCurrent() );
}

void MainFrame::fileCloseAll(){
	pendingCloseAll=true;
	for( int k=tabber.size()-1;k>=0;--k ){
		if( !close( k ) ) return;
	}
	pendingCloseAll=false;
}

void MainFrame::fileExit(){
	PostMessage( WM_CLOSE );
}

void MainFrame::fileRecent( UINT id ){
	id-=333;
	if( id<0 || id>=prefs.recentFiles.size() ) return;
	open( prefs.recentFiles[id] );
}

void MainFrame::applyNavigatorToolbarStyle(){
	if(!::IsWindow(toolBar.GetSafeHwnd())) return;
	CToolBarCtrl &control=toolBar.GetToolBarCtrl();
	if(prefs.navigatorUseIcons){
		control.ModifyStyle(TBSTYLE_LIST,0);
		if(gxIdeToolbarImages.GetSafeHandle()) control.SetImageList(&gxIdeToolbarImages);
		toolBar.SetSizes(gxIdeToolbarButtonSize,gxIdeToolbarImageSize);
	}else{
		control.ModifyStyle(0,TBSTYLE_LIST);
	}
	int imageIndex=0;
	for(int index=0;index<toolBar.GetCount();++index){
		UINT command=toolBar.GetItemID(index);
		if(command==ID_SEPARATOR) continue;
		if(prefs.navigatorUseIcons){
			toolBar.SetButtonInfo(index,command,TBBS_BUTTON,imageIndex++);
			toolBar.SetButtonText(index,"");
		}else{
			toolBar.SetButtonInfo(index,command,TBBS_BUTTON|TBBS_AUTOSIZE,-1);
			toolBar.SetButtonText(index,gxNavigatorButtonText(command));
		}
	}
	if(!prefs.navigatorUseIcons) toolBar.GetToolBarCtrl().SendMessage(TB_AUTOSIZE);
	toolBar.Invalidate();
}

void MainFrame::editCut(){
	if( Editor *e=getEditor() ) e->cut();
}

void MainFrame::editCopy(){
	if( Editor *e=getEditor() ) e->copy();
}

void MainFrame::editPaste(){
	if( Editor *e=getEditor() ) e->paste();
}

void MainFrame::editSelectAll(){
	if( Editor *e=getEditor() ) e->selectAll();
}

void MainFrame::editFind(){
	PostNuklearCommand(nuklearSurface,ID_FIND);
}

void MainFrame::editFindNext(){
	if(Editor *e=getEditor()){
		if(e->getFindText().empty())e->find();
		else if(!e->findNext(true))showNuklearAlert("Find","No matching text found.");
	}
}

void MainFrame::editReplace(){
	PostNuklearCommand(nuklearSurface,ID_REPLACE);
}

static bool startProc( const string &proc,HANDLE &rd,HANDLE &process ){
	rd=0;
	process=0;
	HANDLE wr=0;

	SECURITY_ATTRIBUTES sa={sizeof(sa),0,true};

	if( !CreatePipe( &rd,&wr,&sa,0 ) ) return false;

	// The child only needs the write end. If it inherits the read end too,
	// the pipe may never report EOF when the compiler closes its output.
	if( !SetHandleInformation( rd,HANDLE_FLAG_INHERIT,0 ) ){
		CloseHandle( rd );
		CloseHandle( wr );
		rd=0;
		return false;
	}

	STARTUPINFO si={sizeof(si)};
	si.dwFlags=STARTF_USESTDHANDLES;
	si.hStdOutput=si.hStdError=wr;
	PROCESS_INFORMATION pi={0};
	if( CreateProcess( 0,(char*)proc.c_str(),0,0,true,DETACHED_PROCESS,0,0,&si,&pi ) ){
		CloseHandle( pi.hThread );
		CloseHandle( wr );
		process=pi.hProcess;
		return true;
	}

	CloseHandle( rd );
	CloseHandle( wr );
	rd=0;
	return false;
}

// Read compiler output without blocking the IDE's UI thread. The process handle
// lets us wait for either more Windows messages or compiler termination.
static void pumpCompilerMessages( bool &quitRequested ){
	MSG msg;
	while( PeekMessage( &msg,0,0,0,PM_REMOVE ) ){
		if( msg.message==WM_QUIT ){
			quitRequested=true;
			continue;
		}

		CWinApp *app=AfxGetApp();
		if( !app || !app->PreTranslateMessage( &msg ) ){
			TranslateMessage( &msg );
			DispatchMessage( &msg );
		}
	}
}

void MainFrame::settingsBlitzIDE(){
	PostNuklearCommand(nuklearSurface,ID_BLITZIDE_SETTINGS);
}

bool MainFrame::applyNuklearIDEOptions(bool requestedAssociation,bool requestedDirectSave,
		bool requestedProfiling,bool requestedNavigatorIcons,int requestedBackups,string &errorMessage){
	if(requestedAssociation!=prefs.registerBBFileAssociation){
		bool registryOK=requestedAssociation ? BBRegisterDX::Register(&errorMessage) : BBRegisterDX::Unregister(&errorMessage);
		if(!registryOK) return false;
	}
	prefs.registerBBFileAssociation=requestedAssociation;
	prefs.saveDirectToBB=requestedDirectSave;
	prefs.debuggerProfilingEnabled=requestedProfiling;
	bool navigatorStyleChanged=(prefs.navigatorUseIcons!=requestedNavigatorIcons);
	prefs.navigatorUseIcons=requestedNavigatorIcons;
	prefs.edit_backup=max(0,min(99,requestedBackups));
	if(navigatorStyleChanged){ applyNavigatorToolbarStyle(); RecalcLayout(); }
	prefs.close();
	return true;
}

void MainFrame::settingsChangeRenderer(){
	PostNuklearCommand(nuklearSurface,ID_CHANGE_RENDERER);
}

// Propagate the IDE renderer preference to the compiler and any game process it launches.
// CreateProcess with a null environment block inherits the current process environment.
class RendererEnvironmentScope{
public:
	explicit RendererEnvironmentScope( const string &renderer,bool enableProfiling ):
		hadPrevious(false),hadPreviousProfiling(false){
		DWORD required=GetEnvironmentVariableA( "BLITZDX_RENDERER",0,0 );
		if( required ){
			vector<char> buffer( required );
			DWORD copied=GetEnvironmentVariableA( "BLITZDX_RENDERER",&buffer[0],(DWORD)buffer.size() );
			if( copied && copied<buffer.size() ){
				previousValue.assign( &buffer[0],copied );
				hadPrevious=true;
			}
		}
		SetEnvironmentVariableA( "BLITZDX_RENDERER","directx12" );
		required=GetEnvironmentVariableA( "BLITZDX_ENABLE_PROFILING",0,0 );
		if( required ){
			vector<char> buffer( required );
			DWORD copied=GetEnvironmentVariableA( "BLITZDX_ENABLE_PROFILING",&buffer[0],(DWORD)buffer.size() );
			if( copied && copied<buffer.size() ){
				previousProfilingValue.assign( &buffer[0],copied );
				hadPreviousProfiling=true;
			}
		}
		SetEnvironmentVariableA( "BLITZDX_ENABLE_PROFILING",enableProfiling ? "1" : "0" );
	}

	~RendererEnvironmentScope(){
		SetEnvironmentVariableA( "BLITZDX_RENDERER",hadPrevious ? previousValue.c_str() : 0 );
		SetEnvironmentVariableA( "BLITZDX_ENABLE_PROFILING",
			hadPreviousProfiling ? previousProfilingValue.c_str() : 0 );
	}

private:
	bool hadPrevious;
	string previousValue;
	bool hadPreviousProfiling;
	string previousProfilingValue;
	RendererEnvironmentScope( const RendererEnvironmentScope & );
	RendererEnvironmentScope &operator=( const RendererEnvironmentScope & );
};

bool MainFrame::compile( const string &cmd ){
	if( compilerBusy ) return false;
	compilerBusy=true;
	setNuklearOperationStatus("Compiling...");

	RendererEnvironmentScope rendererEnvironment( prefs.renderer,prefs.debuggerProfilingEnabled );

	putenv( "blitzide=1" );

	HANDLE rd=0;
	HANDLE process=0;
	if( !startProc( cmd,rd,process ) ){
		putenv( "blitzide" );
		compilerBusy=false;setNuklearOperationStatus("Compiler launch failed");
		addNuklearConsoleEntry(false,"Compiler could not start","Unable to launch the Blitz compiler.");
		return false;
	}

	// Keep the IDE frame from starting another build while this compiler is
	// active, but continue pumping messages so the frame and progress dialog
	// can repaint and Windows does not mark the IDE as Not Responding.
	string line,err,diagnosticFile;int diagnosticLine=0,diagnosticColumn=0;
	bool stopReading=false;
	bool processFinished=false;
	bool quitRequested=false;

	while( !stopReading ){
		DWORD available=0;
		if( !PeekNamedPipe( rd,0,0,0,&available,0 ) ){
			DWORD pipeError=GetLastError();
			if( pipeError==ERROR_BROKEN_PIPE ) break;
			err="Internal Error reading compiler output";
			break;
		}

		if( available ){
			char buffer[4096];
			DWORD bytesToRead=available<(DWORD)sizeof(buffer) ? available : (DWORD)sizeof(buffer);
			DWORD bytesRead=0;
			if( !ReadFile( rd,buffer,bytesToRead,&bytesRead,0 ) ){
				DWORD readError=GetLastError();
				if( readError==ERROR_BROKEN_PIPE ) break;
				err="Internal Error reading compiler output";
				break;
			}

			for( DWORD i=0;i<bytesRead && !stopReading;++i ){
				char buff=buffer[i];
				if( buff=='\r' ) continue;
				if( buff!='\n' ){
					line+=buff;
					continue;
				}
				if( !line.size() ) continue;

				if( line[0]=='"' ){
					err=line;
					int n=(int)line.find( "\"",1 );
					if( n==string::npos ){
						stopReading=true;
						break;
					}
					if( ++n==(int)line.size() || line[n]!=':' ){
						stopReading=true;
						break;
					}
					string file=line.substr( 1,n-2 );
					line=line.substr(n+1);
					n=(int)line.find( ':' );
					if( !n || n==string::npos ){
						stopReading=true;
						break;
					}
					int row1=atoi(line.substr(0,n));
					line=line.substr(n+1);
					n=(int)line.find( ':' );
					if( !n || n==string::npos ){
						stopReading=true;
						break;
					}
					int col1=atoi(line.substr(0,n));
					line=line.substr(n+1);
					n=(int)line.find( ':' );
					if( !n || n==string::npos ){
						stopReading=true;
						break;
					}
					int row2=atoi(line.substr(0,n));
					line=line.substr(n+1);
					n=(int)line.find( ':' );
					if( !n || n==string::npos ){
						stopReading=true;
						break;
					}
					int col2=atoi(line.substr(0,n));
					line=line.substr(n+1);

					diagnosticFile=file;diagnosticLine=row1;diagnosticColumn=col1;
					err=line;
					stopReading=true;
					break;
				}else if( line.size()<3 || line.find( "..." )!=line.size()-3 ){
					err=line;
					stopReading=true;
					break;
				}

				if( line.find( "Executing" )==0 ){
					// The compiler has handed off execution. Preserve the previous
					// behavior and return without waiting for the game process.
					stopReading=true;
					break;
				}

				line="";
			}

			pumpCompilerMessages( quitRequested );
			continue;
		}

		if( processFinished || WaitForSingleObject( process,0 )==WAIT_OBJECT_0 ) break;

		DWORD waitResult=MsgWaitForMultipleObjects( 1,&process,FALSE,50,QS_ALLINPUT );
		if( waitResult==WAIT_OBJECT_0 ){
			processFinished=true;
		}else if( waitResult==WAIT_OBJECT_0+1 ){
			pumpCompilerMessages( quitRequested );
		}else if( waitResult==WAIT_FAILED ){
			err="Unable to wait for compiler process";
			break;
		}
	}

	CloseHandle( rd );
	CloseHandle( process );
	compilerBusy=false;
	if( quitRequested ) PostQuitMessage( 0 );
	putenv( "blitzide" );

	setNuklearOperationStatus(err.empty()?"Ready":"Compile failed");
	if(!err.empty()){
		bool warning=err.find("warning")!=string::npos||err.find("Warning")!=string::npos;
		string summary=warning?"Compiler warning":"Compile error";
		if(err.find("Memory Access Violation")!=string::npos||err.find("Access Violation")!=string::npos)summary="Memory access violation";
		addNuklearConsoleEntry(warning,summary,err,diagnosticFile,diagnosticLine,diagnosticColumn);
	}
	return err.empty();
}

void MainFrame::build( bool exec,bool publish ){
	Editor *e=getEditor();
	if( !e ) return;

	string src_file=e->getName();

	for( int k=tabber.size()-1;k>=0;--k ){
		if( Editor *e=getEditor( k ) ){
			if( e->getModified() && e->getName().size() ){
				if( !save(k) ) return;
			}
		}
	}

	string opts=" ";

	if( prefs.prg_debug ) opts+="-d ";

	if( publish ){
		string exe=src_file;
		if( exe.size() ){
			int n=exe.find( '.' );
			if( n!=string::npos ) exe=exe.substr( 0,n );
		}else{
			exe="untitled";
		}

		static char *exeFilter="Executable files (*.exe)|*.exe||";
		int t=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|OFN_OVERWRITEPROMPT;
		CFileDialog fd( false,"exe",exe.c_str(),t,exeFilter );
		fd.m_ofn.lpstrTitle="Select executable filename";
		fd.m_ofn.lpstrInitialDir="./";
		if( fd.DoModal()==IDCANCEL ) return;

		opts+="-o \""+string( fd.GetPathName() )+"\" ";
	}else if( !exec ){
		opts+="-c ";
	}

	string src=src_file;

	if( !src.size() ){
#ifdef _WIN64
		CreateDirectoryA( (prefs.homeDir+"\\Games").c_str(),0 );
#endif
		src = prefs.homeDir + "\\Games\\tmp.bb";
		int om=ios_base::binary|ios_base::out|ios_base::trunc;
		ofstream out( src.c_str(),om );
		if( !out.good() ){
			string e="Error writing file \""+src+"\"";
			showNuklearAlert("File error",e);
			return;
		}
		e->getText( out );
		out.close();
		e->setName( src );
	}else{
		prefs.prg_lastbuild=e->getName();
	}

	bool compiled=compile( blitzCompilerPath()+" -q "+opts+" \""+src+"\" "+prefs.cmd_line );

	if( !src_file.size() ) e->setName( "" );
	if(!compiled)return;
}

void MainFrame::programExecute(){
	build( true,false );
}

void MainFrame::programReExecute(){
	if( prefs.prg_lastbuild.size() && open( prefs.prg_lastbuild ) ){
		build( true,false );
	}
}

void MainFrame::programCompile(){
	build( false,false );
}

void MainFrame::programPublish(){
	Editor *e=getEditor();if( !e ) return;
	if( prefs.prg_debug ){
		publishConfirmOpen=true;return;
	}
	build( false,true );
}

void MainFrame::programCommandLine(){
	PostNuklearCommand(nuklearSurface,ID_COMMANDLINE);
}

void MainFrame::programDebug(){
	prefs.prg_debug=!prefs.prg_debug;
}

void MainFrame::helpHome(){
	HtmlHelp *h=findHelp();
	string t;
	t="index.html";
	h->Navigate( (prefs.homeDir+"/help/"+t).c_str() );
}

void MainFrame::helpAutodoc(){
	HtmlHelp *h=findHelp();
	h->Navigate( (prefs.homeDir+"/help/autodoc.html").c_str() );
}

void MainFrame::helpCredits(){HtmlHelp *h=findHelp();h->Navigate((prefs.homeDir+"/help/credits.html").c_str());}
void MainFrame::helpLanguage(){HtmlHelp *h=findHelp();h->Navigate((prefs.homeDir+"/help/language/index.html").c_str());}
void MainFrame::helpCommands(){HtmlHelp *h=findHelp();h->Navigate((prefs.homeDir+"/help/commands/index.htm").c_str());}

void MainFrame::helpBack(){
	if( HtmlHelp *h=findHelp() ) h->GoBack();
}

void MainFrame::helpForward(){
	if( HtmlHelp *h=findHelp() ) h->GoForward();
}

void MainFrame::helpAbout(){
	const MSG *message=GetCurrentMessage();
	PostNuklearCommand(nuklearSurface,message&&message->message==WM_COMMAND&&LOWORD(message->wParam)==ID_DEVELOPER_ACCESS?ID_DEVELOPER_ACCESS:ID_ABOUT);
}

void MainFrame::ctrlTab(){
	int n=tabber.getCurrent()+1;
	if( n>=tabber.size() ) n-=tabber.size();
	tabber.setCurrent( n );
}

void MainFrame::ctrlShiftTab(){
	int n=tabber.getCurrent()-1;
	if( n<0 ) n+=tabber.size();
	tabber.setCurrent( n );
}

void MainFrame::escape(){
	if( !prefs.win_notoolbar ){
		toolBar.ShowWindow( SW_HIDE );
		statusBar.ShowWindow( SW_HIDE );
		prefs.win_notoolbar=true;
	}else{
		toolBar.ShowWindow( SW_SHOW );
		statusBar.ShowWindow( SW_SHOW );
		prefs.win_notoolbar=false;
	}
	RECT r;GetClientRect( &r );
	int w=r.right-r.left,h=r.bottom-r.top;
	int n=prefs.win_maximized ? SIZE_MAXIMIZED : SIZE_RESTORED;
	PostMessage( WM_SIZE,n,(h<<16)|w );
}

void MainFrame::updateCmdUIRange( CCmdUI *ui ){
	int n=ui->m_nID-333;
	if( n>=0 && n<prefs.recentFiles.size() ){
		ui->Enable( true );
	}else{
		ui->Enable( false );
	}
}

void MainFrame::updateCmdUI( CCmdUI *ui ){
	int k;

	Editor *e=getEditor();

	switch( ui->m_nID ){
	case ID_NEW:case ID_OPEN:case ID_HOME:
		ui->Enable( true );
		break;
	case ID_DEBUG:
		ui->SetCheck( prefs.prg_debug );ui->Enable( true );
		break;
	case ID_CLOSE:case ID_PRINT:
		ui->Enable( !!e );
		break;
	case ID_CLOSEALL:
		for( k=0;k<tabber.size() && !getEditor(k);++k ){}
		ui->Enable( k<tabber.size() );
		break;
	case ID_CUT:case ID_COPY:
		if( !!e ){
			ui->Enable( e->canCutCopy() );
		}else ui->Enable( false );
		break;
	case ID_PASTE:
		if( !!e ){
			ui->Enable( e->canPaste() );
		}else ui->Enable( false );
		break;
	case ID_SELECTALL:case ID_QUICKHELP:
	case ID_FIND:case ID_FINDNEXT:case ID_REPLACE:
	case ID_EXECUTE:case ID_COMPILE:case ID_PUBLISH:
		ui->Enable( !!e );
		break;
	case ID_REEXECUTE:
		ui->Enable( prefs.prg_lastbuild.size() );
		break;
	case ID_COMMANDLINE:
		ui->Enable( true );
		break;
	case ID_SAVE:case ID_SAVEAS:
		ui->Enable( !!e );
		break;
	case ID_SAVEALL:
		for( k=0;k<tabber.size() && !getEditor(k);++k ){}
		ui->Enable( k<tabber.size() );
		break;
	case ID_BACK:case ID_FORWARD:
		ui->Enable( getHelp()!=0 );
		break;
	case ID_ESCAPE:
		ui->SetCheck( !prefs.win_notoolbar );
		break;
	default:
		ui->Enable( false );
	}
}

static string commandURL( const string &t ){

	static char *dirs[]={
		"help\\commands\\2d_commands\\",
#ifdef PRO
		"help\\commands\\3d_commands\\",
#endif
		0
	};

	char **dir_p=dirs;

	while( char *dir=*dir_p++ ){
		WIN32_FIND_DATA fd;
		string path=prefs.homeDir+"/"+dir+t+".htm";
		HANDLE h=FindFirstFile( path.c_str(),&fd );
		if( h==INVALID_HANDLE_VALUE ) continue;
		FindClose( h );
		return path;
	}
	return "";
}

void MainFrame::quick_Help(){
	if( Editor *e=getEditor() ){
		//look for keyword at cursor...
		string t=e->getKeyword();if( !t.size() ) return;
		statusBar.SetPaneText( 0,quickHelp( t ).c_str() );
		if( t!=last_quick_help ){
			last_quick_help=t;
			return;
		}
		string url=commandURL( t );
		if( !url.size() ){
			string ex="Unable to open help file for \""+t+"\"";
			showNuklearAlert("Help error",ex);
			return;
		}
		if( HtmlHelp *h=findHelp() ){
			h->Navigate( url.c_str(),0,0 );
		}
	}
}

void MainFrame::OnActivate( UINT state,CWnd *other,BOOL min ){
	CFrameWnd::OnActivate( state,other,min );

	if( Editor *e=getEditor() ){
		if( state!=WA_ACTIVE && state!=WA_CLICKACTIVE ) return;
		e->SetFocus();
	}
}
