#include "stdafx.h"
#include "resource.h"
#include "BlitzIDEOptions.h"

class BlitzIDEOptionsDialog : public CDialog{
public:
    BlitzIDEOptionsDialog(CWnd *parent,bool registerBBFiles,bool saveDirect,
                          bool enableProfiling,bool useIcons):
        CDialog(IDD_BLITZIDE_SETTINGS,parent),
        registerBBFileAssociation(registerBBFiles),
        saveDirectToBB(saveDirect),
        debuggerProfilingEnabled(enableProfiling),
        navigatorUseIcons(useIcons){}

    BOOL OnInitDialog(){
        CDialog::OnInitDialog();
#if defined(_WIN64)
        SetDlgItemText(IDC_CURRENT_ARCHITECTURE_VALUE, "x64 (64-bit)");
#else
        SetDlgItemText(IDC_CURRENT_ARCHITECTURE_VALUE, "x86 (32-bit)");
#endif
        CheckDlgButton(IDC_REGISTER_BB_ASSOC,
            registerBBFileAssociation ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(IDC_SAVE_DIRECT_BB,
            saveDirectToBB ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(IDC_ENABLE_GPU_CPU_PROFILING,
            debuggerProfilingEnabled ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(IDC_NAVIGATOR_USE_ICONS,
            navigatorUseIcons ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }

    void OnOK(){
        registerBBFileAssociation=(IsDlgButtonChecked(IDC_REGISTER_BB_ASSOC)==BST_CHECKED);
        saveDirectToBB=(IsDlgButtonChecked(IDC_SAVE_DIRECT_BB)==BST_CHECKED);
        debuggerProfilingEnabled=(IsDlgButtonChecked(IDC_ENABLE_GPU_CPU_PROFILING)==BST_CHECKED);
        navigatorUseIcons=(IsDlgButtonChecked(IDC_NAVIGATOR_USE_ICONS)==BST_CHECKED);
        CDialog::OnOK();
    }

    bool getRegisterBBFileAssociation()const{ return registerBBFileAssociation; }
    bool getSaveDirectToBB()const{ return saveDirectToBB; }
    bool getDebuggerProfilingEnabled()const{ return debuggerProfilingEnabled; }
    bool getNavigatorUseIcons()const{ return navigatorUseIcons; }

private:
    bool registerBBFileAssociation;
    bool saveDirectToBB;
    bool debuggerProfilingEnabled;
    bool navigatorUseIcons;
};

bool ShowBlitzIDEOptions(CWnd *parent,
                         bool currentRegisterBBFileAssociation,
                         bool currentSaveDirectToBB,
                         bool currentDebuggerProfilingEnabled,
                         bool currentNavigatorUseIcons,
                         bool &registerBBFileAssociation,
                         bool &saveDirectToBB,
                         bool &debuggerProfilingEnabled,
                         bool &navigatorUseIcons){
    BlitzIDEOptionsDialog dialog(parent,currentRegisterBBFileAssociation,
        currentSaveDirectToBB,currentDebuggerProfilingEnabled,currentNavigatorUseIcons);
    if(dialog.DoModal()!=IDOK) return false;
    registerBBFileAssociation=dialog.getRegisterBBFileAssociation();
    saveDirectToBB=dialog.getSaveDirectToBB();
    debuggerProfilingEnabled=dialog.getDebuggerProfilingEnabled();
    navigatorUseIcons=dialog.getNavigatorUseIcons();
    return true;
}
