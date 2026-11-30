// The game-code half of function coverage (debugging; see recomp/runtime/cover.cpp and NOTES.md,
// "Function coverage"). Only a coverage build of the game's code holds this file: there every
// recompiled function reports its name while coverage is on (cover_prologue.h, forced into the
// sources by tools/build_cover.ps1). nier.exe asks for NierCoverLink after loading the DLL and gets
// the switch to turn and gives the function to report to.
extern "C" unsigned char gCoverOn = 0;

static void (*gReport)(const char* name) = nullptr;

extern "C" void CoverHit(const char* name)
{
    if (gReport) gReport(name);
}

extern "C" __declspec(dllexport) unsigned char* NierCoverLink(void (*report)(const char* name))
{
    gReport = report;
    return &gCoverOn;
}
