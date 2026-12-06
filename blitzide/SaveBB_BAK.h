#ifndef SAVE_BB_BAK_H
#define SAVE_BB_BAK_H

#include <string>

// Creates the IDE's existing numbered backup generations next to the source
// file (for example, project.bb_bak1 and project.bb_bak2).
// A non-positive generation count disables backup creation.
namespace SaveBB_BAK{
    void CreateBackups(const std::string &sourceFile,int backupCount);
}

#endif
