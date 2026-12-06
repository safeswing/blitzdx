#ifndef BLITZ_IDE_OPTIONS_H
#define BLITZ_IDE_OPTIONS_H

class CWnd;

// Displays the BlitzDX IDE settings dialog. Returns false when cancelled.
// The selected values are returned only after the user accepts the dialog.
bool ShowBlitzIDEOptions(CWnd *parent,
                         bool currentRegisterBBFileAssociation,
                         bool currentSaveDirectToBB,
                         bool &registerBBFileAssociation,
                         bool &saveDirectToBB);

#endif
