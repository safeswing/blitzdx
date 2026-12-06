#include "stdafx.h"
#include "resource.h"
#include "BlitzIDEOptions.h"

class BlitzIDEOptionsDialog : public CDialog{
public:
    BlitzIDEOptionsDialog(CWnd *parent,bool registerBBFiles,bool saveDirect):
        CDialog(IDD_BLITZIDE_SETTINGS,parent),
        registerBBFileAssociation(registerBBFiles),
        saveDirectToBB(saveDirect){}

    BOOL OnInitDialog(){
        CDialog::OnInitDialog();
        CheckDlgButton(IDC_REGISTER_BB_ASSOC,
            registerBBFileAssociation ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(IDC_SAVE_DIRECT_BB,
            saveDirectToBB ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }

    void OnOK(){
        registerBBFileAssociation=(IsDlgButtonChecked(IDC_REGISTER_BB_ASSOC)==BST_CHECKED);
        saveDirectToBB=(IsDlgButtonChecked(IDC_SAVE_DIRECT_BB)==BST_CHECKED);
        CDialog::OnOK();
    }

    bool getRegisterBBFileAssociation()const{
        return registerBBFileAssociation;
    }

    bool getSaveDirectToBB()const{
        return saveDirectToBB;
    }

private:
    bool registerBBFileAssociation;
    bool saveDirectToBB;
};

bool ShowBlitzIDEOptions(CWnd *parent,
                         bool currentRegisterBBFileAssociation,
                         bool currentSaveDirectToBB,
                         bool &registerBBFileAssociation,
                         bool &saveDirectToBB){
    BlitzIDEOptionsDialog dialog(parent,currentRegisterBBFileAssociation,
                                 currentSaveDirectToBB);
    if(dialog.DoModal()!=IDOK) return false;
    registerBBFileAssociation=dialog.getRegisterBBFileAssociation();
    saveDirectToBB=dialog.getSaveDirectToBB();
    return true;
}
