
#ifndef MAINFRAME_H
#define MAINFRAME_H

#include "editor.h"
#include "htmlhelp.h"
#include "tabber.h"

struct NuklearConsoleEntry{string summary,details,file;int line,column;bool warning;NuklearConsoleEntry():line(0),column(0),warning(false){}};

class MainFrame : public CFrameWnd,public HelpListener,EditorListener,TabberListener{
public:
	MainFrame();

	Editor *getEditor();
	void setTitle( const string &s );
	int nuklearTabCount()const;
	int nuklearCurrentTab()const;
	bool nuklearCurrentIsEditor()const;
	string nuklearTabText(int index)const;
	string nuklearCurrentText();
	void nuklearSetText(const string &text,int cursor);
	void nuklearSetSelection(int cursor,int selectionStart,int selectionEnd);
	int nuklearTextCursor();
	void nuklearTextSelection(int &start,int &end);
	string nuklearFindText();
	string nuklearReplaceText();
	bool nuklearPerformFind(const string &text,bool matchCase,bool wholeWord,bool pointCursor);
	bool nuklearPerformReplace(const string &text,const string &replacement,bool matchCase,bool wholeWord,bool pointCursor);
	void nuklearApplyRenderer(const string &renderer);
	void nuklearApplyCommandLine(const string &commandLine);
	bool nuklearDeveloperLogin(const string &password,string &errorMessage);
	void setNuklearOperationStatus(const string &status);
	void showNuklearAlert(const string &title,const string &message);
	bool nuklearAlertPending()const;
	string nuklearAlertTitle()const;
	string nuklearAlertMessage()const;
	void clearNuklearAlert();
	int nuklearConsoleCount()const;
	NuklearConsoleEntry nuklearConsoleEntry(int index)const;
	void addNuklearConsoleEntry(bool warning,const string &summary,const string &details,const string &file="",int line=0,int column=0);
	void clearNuklearConsole();
	void refreshNuklearConsole();
	void openNuklearConsoleLocation(int index);
	bool openNuklearProjectFile(const string &file);
	bool runNuklearGeneratedProgram(const string &file);
	void saveNuklearFiles();
	bool nuklearCloseConfirmationPending()const;
	string nuklearCloseConfirmationText()const;
	void resolveNuklearCloseConfirmation(int response);
	bool nuklearPublishConfirmationPending()const;
	string nuklearStatus();
	void nuklearSelectTab(int index);
	void syncNuklearPane();
	void setNuklearMenuPopup(bool open);
	bool applyNuklearIDEOptions(bool registerAssociation,bool directSave,bool profiling,bool navigatorIcons,int backups,string &errorMessage);

	DECLARE_DYNAMIC( MainFrame )
	DECLARE_MESSAGE_MAP()

	afx_msg int  OnCreate( LPCREATESTRUCT lpCreateStruct );
	afx_msg void OnClose();
	afx_msg void OnDestroy();
	afx_msg BOOL OnEraseBkgnd( CDC *dc );
	afx_msg void OnSize( UINT type,int w,int h );
	afx_msg void quick_Help();

	afx_msg void fileNew();
	afx_msg void fileOpen();
	afx_msg void fileClose();
	afx_msg void fileCloseAll();
	afx_msg void fileSave();
	afx_msg void fileSaveAs();
	afx_msg void fileSaveAll();
	afx_msg void filePrint();
	afx_msg void fileExit();
	afx_msg void fileRecent( UINT id );

	afx_msg void editCut();
	afx_msg void editCopy();
	afx_msg void editPaste();
	afx_msg void editSelectAll();
	afx_msg void editFind();
	afx_msg void editFindNext();
	afx_msg void editReplace();

	afx_msg void programExecute();
	afx_msg void programReExecute();
	afx_msg void programCompile();
	afx_msg void programPublish();
	afx_msg void programCommandLine();
	afx_msg void programDebug();

	afx_msg void helpHome();
	afx_msg void helpAutodoc();
	afx_msg void helpCredits();
	afx_msg void helpLanguage();
	afx_msg void helpCommands();
	afx_msg void helpBack();
	afx_msg void helpForward();
	afx_msg void helpSupport();
	afx_msg void helpAbout();
	afx_msg void settingsChangeRenderer();
	afx_msg void settingsBlitzIDE();

	afx_msg void logSyn();
	afx_msg void logIR();
	afx_msg void logASM();
	afx_msg void logMsgs();
	afx_msg void noExecute();

	afx_msg void updateCmdUI( CCmdUI *ui );
	afx_msg void updateCmdUIRange( CCmdUI *ui );
	afx_msg void ctrlTab();
	afx_msg void ctrlShiftTab();
	afx_msg void escape();
	afx_msg void OnActivate( UINT state,CWnd *other,BOOL min );
	afx_msg LRESULT OnNuklearCloseResponse(WPARAM response,LPARAM);
	afx_msg LRESULT OnNuklearPublishResponse(WPARAM response,LPARAM);
	afx_msg LRESULT OnNuklearLayoutSync(WPARAM,LPARAM);
	afx_msg LRESULT OnNuklearTabSelect(WPARAM index,LPARAM);
	afx_msg BOOL OnCopyData(CWnd *sender,COPYDATASTRUCT *data);

private:
	Tabber tabber;
	CToolBar toolBar;
	CStatusBar statusBar;

	map<CWnd*,Editor*> editors;
	map<CWnd*,HtmlHelp*> helps;

	string last_quick_help;

	HtmlHelp *getHelp();
	HtmlHelp *getHelp( int index );
	HtmlHelp *findHelp();

	Editor *getEditor( int index );

	bool exit_flag;
	HWND nuklearSurface;
	HWND consolePane;
	bool nuklearMenuPopup;
	bool compilerBusy,nuklearAlertOpen;
	bool closeConfirmOpen,pendingExit,pendingCloseAll;
	bool publishConfirmOpen;
	int closeConfirmIndex;
	string operationStatus,alertTitle,alertMessage;
	vector<NuklearConsoleEntry> consoleEntries;

	void insertRecent( const string &f );
	void applyNavigatorToolbarStyle();
	void newed( const string &t );
	bool open( const string &f );
	bool close( int n );
	void closeNow( int n );
	bool save( int n );

	bool compile( const string &cmd );
	void build( bool exec,bool publish );

	//editorlistener
	void cursorMoved( Editor *editor );

	//tabberlistener
	void currentSet( Tabber *tabber,int index );

	//htmlhelplistener
	void helpOpen( HtmlHelp *help,const string &file );
	void helpTitleChange( HtmlHelp *help,const string &title );
};

#endif
