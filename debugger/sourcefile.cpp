
#include "stdafx.h"
#include "sourcefile.h"
#include "prefs.h"

IMPLEMENT_DYNAMIC( SourceFile,CEdit )
BEGIN_MESSAGE_MAP( SourceFile,CEdit )
	ON_WM_CREATE()
	ON_WM_CTLCOLOR_REFLECT()
END_MESSAGE_MAP()

SourceFile::SourceFile(){
}

SourceFile::~SourceFile(){
}

int SourceFile::OnCreate( LPCREATESTRUCT lpCreateStruct ){
	CEdit::OnCreate( lpCreateStruct );

	SetReadOnly( true );
	SetFont( &prefs.editFont );
	backgroundBrush.CreateSolidBrush( prefs.rgb_bkgrnd );

	return 0;
}

HBRUSH SourceFile::CtlColor( CDC *dc,UINT ctlColor ){
	dc->SetTextColor( prefs.rgb_default );
	dc->SetBkColor( prefs.rgb_bkgrnd );
	return (HBRUSH)backgroundBrush.GetSafeHandle();
}

void SourceFile::highLight( int row,int col ){
	int linePos=LineIndex( row );
	if( linePos<0 ) return;
	int pos=linePos+col;
	bool quote=false;
	int end=pos,len=GetWindowTextLength();
	vector<char> text(len+1);
	GetWindowText( &text[0],len+1 );
	while( end<len ){
		char ch=text[end];
		if( ch=='\"' ) quote=!quote;
		if( !quote && (ch==':' || !isprint( ch )) ) break;
		++end;
	}
	SetSel( pos,end );
}
