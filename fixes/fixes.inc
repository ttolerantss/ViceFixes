// Every fix in ViceFixes.asi, by id. A fix's id is its folder under fixes/ and the name of its own .asi.
// build.bat builds each X(...) listed here. The game's Settings screen takes 8 rows, given in this order: 7 switches plus
// First Person's FOV row; the fixes after that (NpcClothing, QuitGame, HideStore, JacketRestore) are set in ViceFixes.ini only.
#define VF_EACH(X) \
    X(MoreVehicleStorage) \
    X(NoScreenFilter) \
    X(GasCan) \
    X(NoFlightLimits) \
    X(Prone) \
    X(NoForcedWalk) \
    X(FirstPerson) \
    X(NpcClothing) \
    X(QuitGame) \
    X(HideStore) \
    X(JacketRestore)
