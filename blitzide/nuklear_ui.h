#ifndef NUKLEAR_UI_H
#define NUKLEAR_UI_H

#include <windows.h>

#define WM_NUKLEAR_COMMAND (WM_APP+0x3D1)
#define WM_NUKLEAR_CLOSE_RESPONSE (WM_APP+0x3D2)
#define WM_NUKLEAR_PUBLISH_RESPONSE (WM_APP+0x3D3)
#define WM_NUKLEAR_LAYOUT_SYNC (WM_APP+0x3D4)
#define WM_NUKLEAR_TAB_SELECT (WM_APP+0x3D5)

class MainFrame;

HWND CreateNuklearSurface(HWND parent,MainFrame *frame);
HWND CreateNuklearConsolePane(HWND parent,MainFrame *frame);
void ResizeNuklearSurface(HWND surface,int width,int height);
void ResizeNuklearConsolePane(HWND pane,int y,int width,int height,bool show);
void SetNuklearCompactChrome(HWND surface,bool compact);
void DestroyNuklearSurface(HWND surface);
void PostNuklearCommand(HWND surface,UINT command);

#endif
