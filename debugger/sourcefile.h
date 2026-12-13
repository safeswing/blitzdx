
#ifndef SOURCEFILE_H
#define SOURCEFILE_H

class SourceFile : public CEdit{
	CBrush backgroundBrush;
public:
	SourceFile();
	~SourceFile();

	void highLight( int row,int col );

	DECLARE_DYNAMIC( SourceFile )
	DECLARE_MESSAGE_MAP()

	afx_msg int  OnCreate( LPCREATESTRUCT lpCreateStruct );
	afx_msg HBRUSH CtlColor( CDC *dc,UINT ctlColor );
};

#endif
