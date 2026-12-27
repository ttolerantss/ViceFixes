// Every fix in ViceFixes.asi, by id. A fix's id is its folder under fixes/ and the name of its own .asi.
// build.bat builds each X(...) listed here. The game's Settings screen takes 8 switches, given in this order: the
// fixes after the eighth (QuitGame, HideStore, JacketRestore) are set in ViceFixes.ini only.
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
