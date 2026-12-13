#ifndef NUKLEAR_UI_H
#define NUKLEAR_UI_H

#include <windows.h>

class MainFrame;

HWND CreateNuklearSurface(HWND parent,MainFrame *frame);
void ResizeNuklearSurface(HWND surface,int width,int height);
void DestroyNuklearSurface(HWND surface);

#endif
