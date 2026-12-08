#include "stdafx.h"
#include "resource.h"
#include "editor.h"
#include "findreplace.h"

BEGIN_MESSAGE_MAP(FindReplaceDialog,CDialog)
    ON_BN_CLICKED(IDC_FIND_NEXT_BUTTON,OnFindNext)
    ON_BN_CLICKED(IDC_REPLACE_NEXT_BUTTON,OnReplaceNext)
    ON_WM_CLOSE()
END_MESSAGE_MAP()

FindReplaceDialog::FindReplaceDialog(Editor *owner):
    CDialog(IDD_FIND_REPLACE),editor(owner){
}

BOOL FindReplaceDialog::CreateModeless(CWnd *parent){
    return Create(IDD_FIND_REPLACE,parent);
}

BOOL FindReplaceDialog::OnInitDialog(){
    CDialog::OnInitDialog();
    if(editor){
        string findText=editor->getFindText();
        string replaceText=editor->getReplaceText();
        if(!findText.empty()) SetDlgItemText(IDC_FIND_TEXT,findText.c_str());
        if(!replaceText.empty()) SetDlgItemText(IDC_REPLACE_TEXT,replaceText.c_str());
    }
    CheckDlgButton(IDC_FIND_POINT_CURSOR,BST_UNCHECKED);
    CWnd *findControl=GetDlgItem(IDC_FIND_TEXT);
    if(findControl) findControl->SetFocus();
    return FALSE;
}

void FindReplaceDialog::readOptions(CString &findText,CString &replaceText,
                                    bool &matchCase,bool &wholeWord,bool &pointCursor){
    GetDlgItemText(IDC_FIND_TEXT,findText);
    GetDlgItemText(IDC_REPLACE_TEXT,replaceText);
    matchCase=IsDlgButtonChecked(IDC_FIND_MATCH_CASE)==BST_CHECKED;
    wholeWord=IsDlgButtonChecked(IDC_FIND_WHOLE_WORD)==BST_CHECKED;
    pointCursor=IsDlgButtonChecked(IDC_FIND_POINT_CURSOR)==BST_CHECKED;
}

void FindReplaceDialog::OnFindNext(){
    if(!editor) return;
    CString findText,replaceText;
    bool matchCase=false,wholeWord=false,pointCursor=false;
    readOptions(findText,replaceText,matchCase,wholeWord,pointCursor);
    if(findText.IsEmpty()){
        GetDlgItem(IDC_FIND_TEXT)->SetFocus();
        return;
    }
    editor->performFind(string((LPCSTR)findText),matchCase,wholeWord,pointCursor,true);
}

void FindReplaceDialog::OnReplaceNext(){
    if(!editor) return;
    CString findText,replaceText;
    bool matchCase=false,wholeWord=false,pointCursor=false;
    readOptions(findText,replaceText,matchCase,wholeWord,pointCursor);
    if(findText.IsEmpty()){
        GetDlgItem(IDC_FIND_TEXT)->SetFocus();
        return;
    }
    editor->performReplaceNext(string((LPCSTR)findText),string((LPCSTR)replaceText),
                               matchCase,wholeWord,pointCursor);
}

void FindReplaceDialog::OnCancel(){
    DestroyWindow();
}

void FindReplaceDialog::OnClose(){
    DestroyWindow();
}

void FindReplaceDialog::PostNcDestroy(){
    Editor *owner=editor;
    editor=0;
    if(owner) owner->findDialogClosed(this);
    CDialog::PostNcDestroy();
    delete this;
}
