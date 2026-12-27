## BlitzDX.

Some Basic Information about BlitzDX.
We are aiming to modernize the engine, and overrall compete in the modern engines.
such as DX12, Visual Editors, Rewriting GUI (MFC), x86 to x64, and most important that i think is, BlitzBasic Language programming.

1. Renderer: DX12 **Current**, **Vulkan** Decided
2. Architecture: x64 **Current**, Arm **On Going Planning**. x86 Is unsupported from now on v26.1+
3. Programming Language: BlitzSharp, A hybrid that keeps classic while adding modern features. (old still works)
4. Explanation of BlitzSharp. it simply is adding modern features such as OOP, and related. To eliminate the idea of "Basic"
5. UI: **Nuklear** Current
6. UI Visual: Planned to add inspector, project, viewport, hierarchy
7. Team: Safeswing only. Unityzz testing private builds, helping some few coding and ideas.
8. Goal: Currently we are converting Vanilla SCP:CB to match our fork engine, v26.2. 




# BlitzDX source release (based on Blitz3D by Blitz Research).

## Requirements
* Visual Studio Community 2022–2026 with **"Desktop development with C++"**, **"MFC and ATL support"**, and *(optional)* **"ASP.NET and web development"**.
*(Hyper specifically i used v14.51 MFC/ATL Tools, and v145 build tools/similar)*


*(Looking for the original Blitz3D? Grab the prebuilt version from Releases Github or the Live website)*

## Steps to Build
1. Open `blitz3dx.sln` in Visual Studio 2026.
2. Select the **Release** configuration and rebuild the entire solution.
3. Your output files will be in `_release` and `_release/bin`. You can safely delete the `.pdb`, `.ilk`, and `.pch` files.
4. **FMOD Runtime:** This build uses the dynamic version of the FMOD audio library. When redistributing programs built with BlitzDX, include `fmod.dll` (from `_runtime/bin`) in the same directory as your program's executable *(subject to FMOD's own licensing terms)*.
5. You can also build the **Debug** configuration (tested and working).

---

## License

BlitzDX is released under the **PolyForm Noncommercial License 1.0.0** with a **Game Distribution Exception**, while original Blitz3D components remain under the **zlib/libpng** license.

Required Notice: Copyright (c) 2026 Safeswing. Based on Blitz3D by Mark Sibly / Blitz Research.

GAME DISTRIBUTION EXCEPTION
As a special exception to the PolyForm Noncommercial License 1.0.0 below, you may 
use BlitzDX to develop, build, distribute, and commercially sell standalone video 
games and interactive applications ("Compiled Applications") with zero royalties or 
revenue cuts, subject to the following conditions:

1. No Reselling the Engine: You may not distribute or sell the BlitzDX compiler, 
   IDE, runtime source code, or standalone engine tools as a commercial product 
   or service.
2. Credit Required: You must include the Required Notice above in your application's 
   credits screen, documentation, or about section.
(No royalties, or Paid License. anything that refers to this in official page is probably outdated)



### PolyForm Noncommercial License 1.0.0
*(Full license terms available at https://polyformproject.org/licenses/noncommercial/1.0.0 covering acceptance, copyright, distribution, notices, changes, patents, noncommercial restrictions, and liability waivers.)*

### Original Blitz3D License (zlib/libpng)
Copyright (c) 2013 Blitz Research Ltd. Provided 'as-is' without warranty, permitting free use and modification provided original authorship is not misrepresented and notices are retained.










Blitz3D open source release.

To build Blitz3D you will need:

* Visual Studio Community 2017. Install "Desktop development with C++" plus "MFC and ATL support" plus "ASP.NET and web development".

Too lazy to build? Grab the prebuilt version from https://blitzresearch.itch.io/

Steps to build:

1) Open blitz3d.dsw in virtual studio 2017.

2) Select release config and rebuild the entire solution.

3) All done! You can find output files in the _release and _release/bin dirs. Feel free to delete .pdb and .ilk files here.

4) Note: This version of blitzplus uses the dynamic version of the fmod audio lib. When redistributing programs built with blitzplus_msvc2017, you will need to also include the fmod.dll file found in the _runtime/bin directory with your programs. This should be placed in the same directory as your program's executable.

5) You can also try building the debug version, although this hasn't been well tested.

Blitz3d is released under the zlib/libpng license.

The zlib/libpng License

Copyright (c) 2013 Blitz Research Ltd

This software is provided 'as-is', without any express or implied warranty. In no event will the authors be held liable for any damages arising from the use of this software.

Permission is granted to anyone to use this software for any purpose, including commercial applications, and to alter it and redistribute it freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not claim that you wrote the original software. If you use this software in a product, an acknowledgment in the product documentation would be appreciated but is not required.

2. Altered source versions must be plainly marked as such, and must not be misrepresented as being the original software.

3. This notice may not be removed or altered from any source distribution.
