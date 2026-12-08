
#include "std.h"
#include "gxtimer.h"
#include "gxruntime.h"

gxTimer::gxTimer( gxRuntime *rt,int hertz ):
runtime(rt),ticks_get(0),ticks_put(0){
	event=CreateEvent( 0,false,false,0 );
	timerID=timeSetEvent( 1000/hertz,0,timerCallback,reinterpret_cast<DWORD_PTR>(this),TIME_PERIODIC );
}

gxTimer::~gxTimer(){
	timeKillEvent( timerID );
	CloseHandle( event );
}

void CALLBACK gxTimer::timerCallback( UINT id,UINT msg,DWORD_PTR user,DWORD_PTR dw1,DWORD_PTR dw2 ){
	gxTimer *t=reinterpret_cast<gxTimer*>(user);
	++t->ticks_put;
	SetEvent( t->event );
}

int gxTimer::wait(){
	for(;;){
		if( WaitForSingleObject( event,1000 )==WAIT_OBJECT_0 ) break;
	}
	int n=ticks_put-ticks_get;
	ticks_get+=n;
	return n;
}

