#include <string>
#include <windows.h>

using namespace std;
//vial 2156253213sad1983gia83bb9e39r9093i9923s09-12307h123124hbjviasdf21
static const char *bb_err=
"Error when creating BlitzDX process. You may have pre release, or its corrupted. if none matches contact owner";
//ERR: 5318008c.

static string getAppDir(){
	char buff[MAX_PATH];
	if (GetModuleFileName(0, buff, MAX_PATH)) {
		string t = buff;
		int n = t.find_last_of('\\');
		if (n != string::npos) t = t.substr(0, n);
		return t;
	}
	return "";
}

static bool fileExists( const string &path ){
	DWORD attributes=GetFileAttributesA( path.c_str() );
	return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY);
}

static void fail( const char *p ){
	::MessageBox( 0,p,"Blitz Basic Error",MB_SETFOREGROUND|MB_TOPMOST|MB_ICONERROR );
	ExitProcess(-1);
}

int _stdcall WinMain( HINSTANCE inst,HINSTANCE prev,char *cmd,int show ){

	//Ugly hack to get application dir... Hacks? why are you doing hacks.
	string appDir=getAppDir();
	string installRoot=appDir;
	string idePath=appDir+"\\bin\\ide.exe";
#ifdef _WIN64
	// The x64 development output places the IDE beside this launcher in
	// _release\\bin\\x64 and keeps the installation root two levels above.
	string adjacentIDE=appDir+"\\ide.exe";
	if( fileExists( adjacentIDE ) ){
		idePath=adjacentIDE;
		for( int level=0;level<2;++level ){
			int slash=installRoot.find_last_of( "\\/" );
			if( slash==string::npos ) break;
			installRoot=installRoot.substr( 0,slash );
		}
	}
#endif
	putenv( ("blitzpath="+installRoot).c_str() );
	SetCurrentDirectory( installRoot.c_str() );
	string command="\""+idePath+"\" "+cmd;

    STARTUPINFO si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si,sizeof(si));si.cb=sizeof(si);
	if( !CreateProcessA( idePath.c_str(),(char*)command.c_str(),0,0,0,0,0,0,&si,&pi ) ){
		char detail[512]={0};
		FormatMessageA( FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,0,
			GetLastError(),0,detail,sizeof(detail),0 );
		string message=string(bb_err)+"\n\nIDE path: "+idePath+"\n"+detail;
		fail( message.c_str() );
	}

	//wait for BB to start.
	WaitForInputIdle( pi.hProcess,INFINITE );

    // Close process and thread handles. 
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );

	return 0;
}



