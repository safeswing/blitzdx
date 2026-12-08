#ifndef FIND_REPLACE_DIALOG_H
#define FIND_REPLACE_DIALOG_H

#include <afxwin.h>

class Editor;

class FindReplaceDialog : public CDialog{
public:
    explicit FindReplaceDialog(Editor *editor);
    BOOL CreateModeless(CWnd *parent);
    void detachEditor(){ editor=0; }

protected:
    virtual BOOL OnInitDialog();
    virtual void OnCancel();
    afx_msg void OnFindNext();
    afx_msg void OnReplaceNext();
    afx_msg void OnClose();
    virtual void PostNcDestroy();
    DECLARE_MESSAGE_MAP()

private:
    Editor *editor;
    void readOptions(CString &findText,CString &replaceText,
                     bool &matchCase,bool &wholeWord,bool &pointCursor);
};

#endif
