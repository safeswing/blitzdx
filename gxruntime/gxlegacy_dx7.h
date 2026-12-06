#ifndef GXLEGACY_DX7_H
#define GXLEGACY_DX7_H

// DirectX 7 compatibility declarations used only by the original renderer.
// Keep these headers out of std.h so renderer-independent GX code does not
// acquire a transitive dependency on DirectDraw or Direct3D 7.
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#endif // GXLEGACY_DX7_H
