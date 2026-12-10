
#ifndef STD_H
#define STD_H

#pragma warning( disable:4786 )

#include "../config/config.h"
#include "../stdutil/stdutil.h"
#include "../gxruntime/gxruntime.h"


// The Blitz3D scene, mesh, texture and surface implementation still uses
// the concrete DX7 GX graphics types. Keep that dependency explicit here
// rather than leaking it through gxruntime.h into every GX runtime translation unit.
#if !defined(BLITZDX_XFILE_X64_TRANSLATION_UNIT)
#include "../gxruntime/gxgraphics.h"
#endif // !BLITZDX_XFILE_X64_TRANSLATION_UNIT

#include <set>
#include <map>
#include <string>
#include <vector>
#include <iostream>
#include <fstream>

using namespace std;

#endif