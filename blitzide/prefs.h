
#ifndef PREFS_H
#define PREFS_H

class Prefs{
public:
	bool prg_debug;
	string prg_lastbuild;

	RECT win_rect;
	bool win_maximized;
	bool win_notoolbar;

	string font_editor,font_tabs,font_debug;
	int font_editor_height,font_tabs_height,font_debug_height;

	int rgb_bkgrnd;		//0
	int rgb_string;		//1
	int rgb_ident;		//2
	int rgb_keyword;	//3
	int rgb_comment;	//4
	int rgb_digit;		//5
	int rgb_default;	//6

	int edit_tabs;
	bool edit_blkcursor;
	int edit_backup;

	string img_toolbar;

	string homeDir;
	CFont conFont,editFont,tabsFont,debugFont;

	vector<string> recentFiles;

	string cmd_line;
	// Preferred graphics backend. Valid values: directx7 or directx12.
	string renderer;
	// Distinguishes a deliberate user choice from the old DX7 default so
	// existing preference files migrate cleanly to the new DX12 default.
	bool rendererExplicit;
	// Register BlitzDX in the Windows Open With list for .bb source files.
	bool registerBBFileAssociation;
	// When true, saves write directly to .bb without creating .bb_bak backups.
	// Defaults to false to preserve the existing backup behavior.
	bool saveDirectToBB;
	// Include CPU/GPU timing reports in the debugger log when enabled.
	bool debuggerProfilingEnabled;
	// Show image-only toolbar buttons in the IDE navigator when enabled.
	bool navigatorUseIcons;
	// Preserve unrecognized preference lines for forward compatibility.
	vector<string> extraPrefsLines;

	void open();
	void close();

private:

	bool editorFontResourceLoaded;
	string editorFontResourcePath;
	void setDefault();
	void createFonts();
};

extern Prefs prefs;

#endif
