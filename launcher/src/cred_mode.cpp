// ****************************************************************************
//
//                  PicoDeck — credential manager visibility toggle
//
//   Calculator code 789789 toggles /Conf/credman.txt, which controls whether
//   SETTINGS shows Credential manager.
//
// ****************************************************************************

#include "../include.h"
#include "cred_mode.h"

#define CRED_MARKER "/Conf/credman.txt"

Bool CredModeEnabled(void)
{
    if (!DiskMounted() && !DiskAutoMount()) return False;
    return FileExist(CRED_MARKER);
}

Bool CredModeToggle(Bool* enabled)
{
    if (!DiskAutoMount()) return False;
    if (FileExist(CRED_MARKER))
    {
        FileDelete(CRED_MARKER);
        *enabled = False;
        return True;
    }
    DirCreate("/Conf");
    sFile f;
    FileInit(&f);
    FileDelete(CRED_MARKER);
    if (!FileCreate(&f, CRED_MARKER)) return False;
    FileClose(&f);
    *enabled = True;
    return True;
}
