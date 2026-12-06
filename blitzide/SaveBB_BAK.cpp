#include "stdafx.h"
#include "SaveBB_BAK.h"

#include <sstream>

namespace SaveBB_BAK{

static std::string backupFileName(const std::string &sourceFile,int generation){
    std::ostringstream name;
    name<<sourceFile<<"_bak"<<generation;
    return name.str();
}

void CreateBackups(const std::string &sourceFile,int backupCount){
    if(sourceFile.empty() || backupCount<=0) return;

    // Shift older generations first so the newest backup always contains
    // the file that existed immediately before the current save.
    for(int generation=backupCount;generation>1;--generation){
        const std::string source=backupFileName(sourceFile,generation-1);
        const std::string destination=backupFileName(sourceFile,generation);
        CopyFileA(source.c_str(),destination.c_str(),FALSE);
    }

    const std::string firstBackup=backupFileName(sourceFile,1);
    CopyFileA(sourceFile.c_str(),firstBackup.c_str(),FALSE);
}

}
