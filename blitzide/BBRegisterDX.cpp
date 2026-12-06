#include "stdafx.h"
#include "BBRegisterDX.h"

#include <shellapi.h>
#include <winreg.h>
#include <string>
#include <stdio.h>

#pragma comment(lib,"shell32.lib")

namespace {

static const char *kProgId = "BlitzDX.BBSource";
static const char *kCapabilitiesPath = "Software\\BlitzDX\\Capabilities";

static bool setRegistryValue(HKEY root,const char *subKey,const char *valueName,
                             DWORD type,const BYTE *data,DWORD dataSize,
                             std::string *errorMessage){
    HKEY key=0;
    LONG result=RegCreateKeyExA(root,subKey,0,0,REG_OPTION_NON_VOLATILE,
                               KEY_SET_VALUE,0,&key,0);
    if(result!=ERROR_SUCCESS){
        if(errorMessage){
            char message[160];
            sprintf(message,"Unable to create registry key '%s' (error %ld).",subKey,result);
            *errorMessage=message;
        }
        return false;
    }
    result=RegSetValueExA(key,valueName,0,type,data,dataSize);
    RegCloseKey(key);
    if(result!=ERROR_SUCCESS){
        if(errorMessage){
            char message[160];
            sprintf(message,"Unable to write registry value '%s' (error %ld).",subKey,result);
            *errorMessage=message;
        }
        return false;
    }
    return true;
}

static bool setString(HKEY root,const char *subKey,const char *valueName,
                      const std::string &value,std::string *errorMessage){
    return setRegistryValue(root,subKey,valueName,REG_SZ,
        (const BYTE*)value.c_str(),(DWORD)value.size()+1,errorMessage);
}

static bool deleteTree(HKEY root,const char *subKey){
    LONG result=RegDeleteTreeA(root,subKey);
    return result==ERROR_SUCCESS || result==ERROR_FILE_NOT_FOUND || result==ERROR_PATH_NOT_FOUND;
}

static bool deleteValue(HKEY root,const char *subKey,const char *valueName){
    HKEY key=0;
    LONG result=RegOpenKeyExA(root,subKey,0,KEY_SET_VALUE,&key);
    if(result==ERROR_FILE_NOT_FOUND || result==ERROR_PATH_NOT_FOUND) return true;
    if(result!=ERROR_SUCCESS) return false;
    result=RegDeleteValueA(key,valueName);
    RegCloseKey(key);
    return result==ERROR_SUCCESS || result==ERROR_FILE_NOT_FOUND;
}

static bool getExecutablePath(std::string &path,std::string *errorMessage){
    char buffer[MAX_PATH];
    DWORD length=GetModuleFileNameA(0,buffer,MAX_PATH);
    if(!length || length>=MAX_PATH){
        if(errorMessage) *errorMessage="Unable to determine the BlitzDX IDE executable path.";
        return false;
    }
    path.assign(buffer,length);
    return true;
}

static std::string getExecutableName(const std::string &path){
    std::string::size_type slash=path.find_last_of("\\/");
    return slash==std::string::npos ? path : path.substr(slash+1);
}

static bool writeOpenWithRegistration(const std::string &exePath,std::string *errorMessage){
    const std::string command="\""+exePath+"\" \"%1\"";
    const std::string appName=getExecutableName(exePath);
    const std::string appKey="Software\\Classes\\Applications\\"+appName;
    const std::string appCommandKey=appKey+"\\shell\\open\\command";
    const std::string appTypesKey=appKey+"\\SupportedTypes";
    const std::string progIdKey=std::string("Software\\Classes\\")+kProgId;
    const std::string progIdCommandKey=progIdKey+"\\shell\\open\\command";
    const std::string progIdIconKey=progIdKey+"\\DefaultIcon";
    const std::string extensionOpenWithKey="Software\\Classes\\.bb\\OpenWithProgids";
    const std::string registeredAppsKey="Software\\RegisteredApplications";
    const std::string capabilitiesKey=kCapabilitiesPath;
    const std::string capabilityAssociationsKey=capabilitiesKey+"\\FileAssociations";
    const std::string iconValue="\""+exePath+"\",0";
    const std::string capabilityPath=capabilitiesKey;
    if(!setString(HKEY_CURRENT_USER,appKey.c_str(),"FriendlyAppName","BlitzDX",errorMessage)) return false;
    if(!setString(HKEY_CURRENT_USER,appCommandKey.c_str(),0,command,errorMessage)) return false;
    if(!setString(HKEY_CURRENT_USER,appTypesKey.c_str(),".bb","",errorMessage)) return false;

    if(!setString(HKEY_CURRENT_USER,progIdKey.c_str(),0,"BlitzDX BASIC Source",errorMessage)) return false;
    if(!setString(HKEY_CURRENT_USER,progIdCommandKey.c_str(),0,command,errorMessage)) return false;
    if(!setString(HKEY_CURRENT_USER,progIdIconKey.c_str(),0,iconValue,errorMessage)) return false;

    if(!setRegistryValue(HKEY_CURRENT_USER,extensionOpenWithKey.c_str(),kProgId,
                         REG_NONE,0,0,errorMessage)) return false;

    if(!setString(HKEY_CURRENT_USER,registeredAppsKey.c_str(),"BlitzDX",capabilityPath,errorMessage)) return false;
    if(!setString(HKEY_CURRENT_USER,capabilitiesKey.c_str(),"ApplicationName","BlitzDX",errorMessage)) return false;
    if(!setString(HKEY_CURRENT_USER,capabilitiesKey.c_str(),"ApplicationDescription",
                  "BlitzDX BASIC development environment",errorMessage)) return false;
    if(!setString(HKEY_CURRENT_USER,capabilityAssociationsKey.c_str(),".bb",kProgId,errorMessage)) return false;

    // Notify Explorer and the Open With UI that the available application list changed.
    SHChangeNotify(SHCNE_ASSOCCHANGED,SHCNF_IDLIST,0,0);
    return true;
}

} // anonymous namespace

namespace BBRegisterDX {

bool Register(std::string *errorMessage){
    std::string exePath;
    if(!getExecutablePath(exePath,errorMessage)) return false;
    return writeOpenWithRegistration(exePath,errorMessage);
}

bool Unregister(std::string *errorMessage){
    bool success=true;
    const std::string appTypesKey="Software\\Classes\\Applications\\ide.exe\\SupportedTypes";
    const std::string extensionOpenWithKey="Software\\Classes\\.bb\\OpenWithProgids";

    // Remove only the advertisement that makes BlitzDX appear as an available
    // Open With choice. Keep the shell open commands and ProgID itself: a user
    // may already have deliberately selected BlitzDX as the default .bb app,
    // and deleting those verbs would break that existing choice.
    if(!deleteValue(HKEY_CURRENT_USER,extensionOpenWithKey.c_str(),kProgId)) success=false;
    if(!deleteValue(HKEY_CURRENT_USER,appTypesKey.c_str(),".bb")) success=false;
    if(!deleteValue(HKEY_CURRENT_USER,"Software\\RegisteredApplications","BlitzDX")) success=false;
    if(!deleteTree(HKEY_CURRENT_USER,"Software\\BlitzDX\\Capabilities")) success=false;

    if(!success){
        if(errorMessage) *errorMessage="Windows could not remove every BlitzDX .bb Open With registration entry.";
        return false;
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED,SHCNF_IDLIST,0,0);
    return true;
}

bool IsRegistered(){
    HKEY key=0;
    LONG result=RegOpenKeyExA(HKEY_CURRENT_USER,
        "Software\\Classes\\.bb\\OpenWithProgids",0,KEY_QUERY_VALUE,&key);
    if(result!=ERROR_SUCCESS) return false;
    result=RegQueryValueExA(key,kProgId,0,0,0,0);
    RegCloseKey(key);
    return result==ERROR_SUCCESS;
}

} // namespace BBRegisterDX
