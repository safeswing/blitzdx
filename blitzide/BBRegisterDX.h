#ifndef BB_REGISTER_DX_H
#define BB_REGISTER_DX_H

#include <string>

// Per-user Windows registration for opening Blitz BASIC (.bb) files with BlitzDX.
// Registration adds BlitzDX to Open With; it never changes the user's default app.
namespace BBRegisterDX {
    bool Register(std::string *errorMessage = 0);
    bool Unregister(std::string *errorMessage = 0);
    bool IsRegistered();
}

#endif
