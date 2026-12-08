#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <commctrl.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <queue>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

namespace faircfg {
    constexpr uint16_t kMinSamplesForStats = 8;
    constexpr uint16_t kMinSamplesForDeal  = 12;
    constexpr uint32_t kMinDiffNoah        = 10000;
    constexpr double   kMinDiscountPct     = 25.0;
    constexpr double   kTrimRatio          = 0.10;
    constexpr double   kOutlierLowFactor   = 0.35;
    constexpr double   kOutlierHighFactor  = 3.00;
    constexpr double   kMediumConfidence   = 0.50;
    constexpr size_t   kMaxFairRows        = 400;
}

namespace walkcfg {
    constexpr double   kApproachMinDistRaw               = 20.0;
    constexpr double   kApproachMaxDistRaw               = 28.0;
    constexpr double   kDecimateMinSegRaw                = 14.0;
    constexpr double   kDecimateCollinearRad             = 0.12;
    constexpr double   kLookaheadRadiusRaw               = 48.0;
    constexpr double   kLookaheadMaxTurnRad              = 0.49;
    constexpr double   kPassedNodeMaxLateralRaw          = 38.0;
    constexpr uint32_t kOpportunityFinalReplanCooldownMs = 350u;
    constexpr uint32_t kOpportunityFinalMaxReplans       = 3u;
    constexpr uint64_t kPostTurnMinSettleMs              = 80ULL;
    constexpr uint64_t kPostTurnMaxSettleMs              = 700ULL;
    constexpr uint64_t kStuckWindowMs                    = 1200ULL;
    constexpr bool     kEnableApproachTap                = false;
}

struct FairStat {
    bool     valid       = false;
    uint32_t sampleCount = 0;
    uint32_t median      = 0;
    uint32_t trimmedMean = 0;
    uint32_t fairPrice   = 0;
    uint32_t p25         = 0;
    uint32_t p75         = 0;
    double   volatility  = 0.0;
    double   confidence  = 0.0;
};

inline double WrapPi(double a) {
    constexpr double kPi = 3.14159265358979323846;
    while (a >  kPi) a -= 2.0 * kPi;
    while (a < -kPi) a += 2.0 * kPi;
    return a;
}

constexpr int IDC_SEARCH_EDIT   = 101;
constexpr int IDC_MAXPRICE_EDIT = 102;
constexpr int IDC_BTN_SCAN_ALL  = 103;
constexpr int IDC_CHK_AUTO      = 104;
constexpr int IDC_BTN_RESET     = 105;
constexpr int IDC_BTN_SAVE_JSON = 106;
constexpr int IDC_LISTVIEW      = 107;
constexpr int IDC_STATUSBAR     = 108;
constexpr int IDC_CHK_BUY       = 109;
constexpr int IDC_RADAR_PANEL   = 110;
constexpr int IDC_RADAR_INFO    = 111;
constexpr int IDC_CHK_MENISSAH  = 112;
constexpr int IDC_TAB_MAIN      = 113;
constexpr int IDC_ARB_LISTVIEW  = 114;
constexpr int IDC_CHK_PROFIT    = 115;
constexpr int IDC_BTN_PAUSE     = 116;
constexpr int IDC_BTN_WALK      = 117;
constexpr int IDC_BTN_TOUR      = 118;
constexpr int IDC_CHK_ALERT     = 119;
constexpr int IDC_CMB_RADAR     = 120;
constexpr int IDC_ARB_SUMMARY   = 121;
constexpr int IDC_BTN_SHOW_ALL  = 122;
constexpr int IDC_CMB_SORT      = 123;
constexpr int IDC_BTN_WALK_BUY  = 124;
constexpr int IDC_CHK_RADAR     = 125;
constexpr int IDC_BTN_OPEN_MKT  = 126;
constexpr int IDC_BTN_OPEN_BUY  = 127;
constexpr int IDC_MIS_LISTVIEW  = 128;
constexpr int IDC_BTN_MIS_SAVE  = 129;
constexpr int IDC_LBL_MIS_SLOT  = 132;
constexpr int IDC_BTN_TOUR_ADD  = 133;
constexpr int IDC_BTN_TOUR_CLEAR = 134;
constexpr int IDC_BTN_TOUR_REC  = 135;
constexpr int IDC_BTN_MIS_HIDE_GRP = 136;
constexpr int IDC_BTN_MIS_CLR_IGN  = 137;
constexpr int IDC_BTN_TOUR_AUTO    = 138;

constexpr UINT WM_PIPE_EVENT    = WM_USER + 10;
constexpr UINT WM_PIPE_STATUS   = WM_USER + 11;
constexpr UINT WM_JSON_SAVED    = WM_USER + 12;
constexpr UINT_PTR TIMER_SCAN   = 1;
constexpr UINT_PTR TIMER_JSON   = 2;
constexpr UINT_PTR TIMER_UI     = 3;
constexpr UINT_PTR TIMER_WALK   = 4;

constexpr uint32_t kFailRetryMoveRaw      = 30; // 3.0m
constexpr uint32_t kFailRetryMoveSq       = kFailRetryMoveRaw * kFailRetryMoveRaw;
constexpr uint64_t kTourBusyWaitMs        = 4000ULL;
constexpr uint64_t kJsonSaveIntervalIdleMs = 2000ULL;
constexpr uint64_t kJsonSaveIntervalWalkMs = 5000ULL;
constexpr uint64_t kReevalThrottleMs      = 150ULL;
constexpr uint32_t kTargetSettleMinMs     = 80;
constexpr uint32_t kTargetSettleMaxMs     = 110;
constexpr uint32_t kFastTargetSettleMinMs = 30;
constexpr uint32_t kFastTargetSettleMaxMs = 45;
constexpr DWORD kDiagLogMaxBytes          = 1024u * 1024u;
constexpr uint64_t kHistoryLogMaxBytes      = 16ULL * 1024ULL * 1024ULL;
constexpr uint64_t kNewRowGlowMs         = 60000ULL;
constexpr double kMaxEstPosDriftRaw       = 12.0;
constexpr int kTabSell                    = 0;
constexpr int kTabBuy                     = 1;
constexpr int kTabArbitrage               = 2;
constexpr int kTabMispriced               = 3;

struct MerchantSlot {
    uint32_t itemId = 0;
    uint16_t count = 0;
    uint16_t durability = 0;
    uint32_t price = 0;
};

struct MerchantRecord {
    uint16_t sellerId = 0;
    bool active = false;
    bool scanned = false;
    bool isBuying = false;
    bool busySkip = false;
    bool busyTemp = false;
    bool failed = false;
    bool searchHit = false;
    bool triedAltSide = false;
    bool hasPos = false;
    bool sideConfirmed = false;
    bool sideFromHint = false;
    bool hasOpportunity = false;
    bool hasAlert = false;
    uint16_t posX = 0;
    uint16_t posZ = 0;
    uint16_t failX = 0;
    uint16_t failZ = 0;
    bool hasFailPos = false;
    uint32_t failCount = 0;
    uint8_t busyCount = 0;
    uint8_t busyStreak = 0;
    uint64_t lastFailTick = 0;
    uint64_t lastBusyTick = 0;
    uint64_t scannedTick = 0;
    uint64_t lastHash = 0;
    uint64_t bannerHash = 0;
    bool bannerUnchanged = false;
    std::string status = "BEKLIYOR";
    std::string sellerName;
    std::string updatedAt;
    std::vector<MerchantSlot> slots;
};

enum class ScanPhase {
    Idle,
    WaitTargetSettle,
    WaitMerchantReply,
    WaitCloseConfirm
};

struct DisplayRow {
    uint16_t sellerId = 0;
    std::string sellerLabel;
    std::string side;
    std::string status;
    int slot = 0;
    uint32_t itemId = 0;
    std::string itemName;
    uint16_t count = 0;
    uint16_t durability = 0;
    uint32_t price = 0;
    double dist = -1.0;
    std::string updatedAt;
};

struct ArbitrageRow {
    uint32_t itemId = 0;
    std::string itemName;
    std::string kind; // "BUY > SELL"
    uint16_t sellSid = 0;
    uint16_t buySid = 0;
    uint32_t minSell = 0;
    std::string sellLabel;
    uint32_t maxBuy = 0;
    std::string buyLabel;
    int64_t profit = 0;
    double profitPct = 0.0;
    size_t sellCount = 0;
    size_t buyCount = 0;
    uint64_t firstSeenTick = 0;
};

struct MispricedRow {
    uint32_t itemId = 0;
    std::string itemName;
    uint16_t sellSid = 0;
    std::string sellLabel;
    uint32_t prevPrice = 0;
    uint32_t curPrice = 0;
    int64_t diff = 0;
    double dropPct = 0.0;
    uint64_t firstSeenTick = 0;
};

HWND g_hwnd = nullptr;
std::atomic<HWND> g_pipeTargetHwnd{ nullptr };
HWND g_searchEdit = nullptr;
HWND g_maxPriceEdit = nullptr;
HWND g_btnScanAll = nullptr;
HWND g_btnPause = nullptr;
HWND g_btnWalk = nullptr;
HWND g_btnWalkBuy = nullptr;
HWND g_btnOpenMkt = nullptr;
HWND g_btnOpenBuy = nullptr;
HWND g_btnShowAll = nullptr;
HWND g_btnTour = nullptr;
HWND g_chkAuto = nullptr;
HWND g_btnReset = nullptr;
HWND g_btnSaveJson = nullptr;
HWND g_tabCtrl = nullptr;
HWND g_listView = nullptr;
HWND g_arbListView = nullptr;
HWND g_misListView = nullptr;
HWND g_btnMisSave = nullptr;
HWND g_btnMisHideGrp = nullptr;
HWND g_btnMisClrIgn = nullptr;
HWND g_lblMisSlot = nullptr;
HWND g_btnTourAdd = nullptr;
HWND g_btnTourClear = nullptr;
HWND g_btnTourRec = nullptr;
HWND g_btnTourAuto = nullptr;
HWND g_chkOnlyProfit = nullptr;
HWND g_arbSummaryLbl = nullptr;
HWND g_statusBar = nullptr;
HWND g_chkBuy = nullptr;
HWND g_chkMenissah = nullptr;
HWND g_chkAlert = nullptr;
HWND g_chkRadar = nullptr;
HWND g_cmbRadar = nullptr;
HWND g_cmbSort = nullptr;
HWND g_radarHwnd = nullptr;
HWND g_radarInfoLbl = nullptr;
HFONT g_font = nullptr;
HFONT g_boldFont = nullptr;
uint64_t g_newRowGlowMs = kNewRowGlowMs;
std::unordered_map<uint64_t, uint64_t> g_arbFirstSeen;
std::unordered_map<uint64_t, uint64_t> g_misFirstSeen;

std::atomic<bool> g_stopPipe{ false };
std::atomic<bool> g_pipeConnected{ false };
std::atomic<DWORD> g_lastPipeError{ 0 };
std::atomic<uint64_t> g_pipeRxOverflowCount{ 0 };
HANDLE g_pipeThread = nullptr;
HANDLE g_pipeStopEvent = nullptr;
HANDLE g_pipeSendEvent = nullptr;
SRWLOCK g_pipeSendLock = SRWLOCK_INIT;
std::deque<std::string> g_pipeSendQueue;

std::atomic<bool> g_ioStop{ false };
HANDLE g_ioThread = nullptr;
HANDLE g_ioWakeEvent = nullptr;
SRWLOCK g_ioLock = SRWLOCK_INIT;
SRWLOCK g_jsonFileLock = SRWLOCK_INIT;
bool g_ioHasJsonJob = false;
uint64_t g_ioPendingJsonGen = 0;
std::string g_ioPendingJson;
std::string g_ioPendingHistory;
std::string g_ioPendingDiag;

std::unordered_map<uint16_t, MerchantRecord> g_merchants;
std::deque<uint16_t> g_scanQueue;
std::unordered_set<uint16_t> g_inQueue;
std::unordered_map<uint32_t, std::string> g_itemNames;
std::unordered_map<uint32_t, std::string> g_baseItemNames100;
std::unordered_map<uint32_t, std::string> g_baseItemNames1000;
std::vector<DisplayRow> g_rows;
std::vector<ArbitrageRow> g_arbRows;
std::vector<MispricedRow> g_misRows;
struct SnapshotMeta {
    int version = 1;
    int lastSlot = 0;
    int nextSlot = 1;
    uint64_t seq = 0;
    uint64_t contentHash = 0;
    std::string lastSavedAt;
};

struct SnapshotMerchant {
    uint16_t sellerId = 0;
    std::string sellerName;
    bool isBuying = false;
    bool hasPos = false;
    uint16_t posX = 0;
    uint16_t posZ = 0;
    std::string status;
    std::string updatedAt;
    std::vector<MerchantSlot> slots;
};

struct MarketSnapshot {
    int version = 1;
    int slot = 0;
    uint64_t seq = 0;
    uint64_t contentHash = 0;
    std::string savedAt;
    std::vector<SnapshotMerchant> merchants;
    std::unordered_map<uint32_t, uint32_t> minSellByItem;
    size_t totalItemCount = 0;
};

enum class PrevCompareSource {
    None = 0,
    MemoryReset,
    SnapshotSave
};

struct PrevCompareState {
    PrevCompareSource source = PrevCompareSource::None;
    int slot = 0;
    uint64_t seq = 0;
    std::string savedAt;
    std::unordered_map<uint32_t, uint32_t> minSellByItem;
};

SnapshotMeta g_snapMeta;
PrevCompareState g_prevCompare;

int g_activeTab = 0;
struct HistStat {
    uint32_t sellRing[256]{};
    uint16_t head = 0;
    uint16_t count = 0;
    mutable uint32_t cachedMedian = 0;
    mutable bool medianDirty = true;
    void AddSell(uint32_t pr) {
        if (pr == 0) return;
        sellRing[head] = pr;
        head = static_cast<uint16_t>((head + 1) & 255u);
        if (count < 256) ++count;
        medianDirty = true;
    }
    uint32_t Median() const {
        if (count == 0) return 0;
        if (!medianDirty) return cachedMedian;
        uint32_t tmp[256];
        for (uint16_t i = 0; i < count; ++i) tmp[i] = sellRing[i];
        size_t mid = (static_cast<size_t>(count) - 1) / 2;
        std::nth_element(tmp, tmp + mid, tmp + count);
        cachedMedian = tmp[mid];
        medianDirty = false;
        return cachedMedian;
    }
};

std::unordered_map<uint32_t, HistStat> g_histStats;
std::unordered_set<uint64_t> g_histSeenSession;
std::unordered_map<uint32_t, uint32_t> g_watchlist;
std::vector<std::string> g_misIgnoredGroups;
std::unordered_set<std::string> g_misIgnoredSet;

enum class TourPhase {
    Off,
    ScanningHere,
    WalkingToWaypoint,
    WalkingToOpportunity
};

bool g_tourActive = false;
TourPhase g_tourPhase = TourPhase::Off;
size_t g_tourIdx = 0;
size_t g_tourStartIdx = 0;
uint64_t g_tourWaitStart = 0;
uint64_t g_tourBubbleDoneTick = 0;
int g_tourSnapCount = 0;
uint32_t g_tourLapCount = 0;
uint64_t g_tourLapStartTick = 0;
struct Waypoint { uint16_t x = 0; uint16_t z = 0; };
std::vector<Waypoint> g_userTourPoints;
std::vector<Waypoint> g_tourDynDetours;
size_t g_tourDetourIdx = 0;
bool g_tourInDetour = false;
size_t g_tourDetoursVisitedLap = 0;
constexpr uint32_t kDynCoverRadiusRaw = 295u;
constexpr uint32_t kDynCoverMaxVerifyRaw = 320u;
wchar_t g_tourPointsPath[MAX_PATH]{};
bool g_isTestPipeMode = false;
bool g_tourRecording = false;
bool g_tourRecHasHeading = false;
double g_tourRecLastHeading = 0.0;
bool g_tourRecHasPrev = false;
uint16_t g_tourRecPrevX = 0;
uint16_t g_tourRecPrevZ = 0;
int g_tourDir = 1;
bool g_tourPauseMidLeg = false;

enum class WalkSteerState {
    AcquireHeading,
    Steering,
    Turning,
    PostTurnSettle,
    Recovery
};

bool g_autoFollow = true;
bool g_scanBuy = true;
bool g_menissahMode = false;
bool g_onlyProfit = true;
bool g_showRadar = true;
bool g_soundAlert = false;
int g_radarMode = 0; // 0=Tarama, 1=Firsatlar, 2=Arama Odagi
bool g_scanPaused = true;
bool g_walking = false;
bool g_walkFirstStep = false;
uint16_t g_walkSid = 0;
uint16_t g_navSid = 0;
uint16_t g_userOpenSid = 0;
uint16_t g_walkTargetX = 0;
uint16_t g_walkTargetZ = 0;
bool g_keyWDown = false;
bool g_keySDown = false;
bool g_keyADown = false;
bool g_keyDDown = false;
bool g_pendingFocusReturnKeyUp = false;
double g_walkRecoveryStartDist = 0.0;
uint64_t g_turnUntilTick = 0;
WalkSteerState g_walkSteerState = WalkSteerState::AcquireHeading;
bool g_walkHeadingValid = false;
double g_walkHeadingAngle = 0.0;
double g_walkPreTurnHeading = 0.0;
double g_walkTurnSign = 1.0;
bool g_walkTurnSignLocked = false;
double g_walkYawRate = 1.20;
wchar_t g_yawRatePath[MAX_PATH]{};
double g_walkPrevErr = 0.0;
uint64_t g_walkLastTurnTick = 0;
uint64_t g_walkTurnStartTick = 0;
uint64_t g_walkTurnEndTick = 0;
uint64_t g_lastPosPacketTick = 0;
uint64_t g_walkWStartTick = 0;
uint64_t g_walkPulsePauseUntil = 0;
uint64_t g_walkPostTurnCooldownUntil = 0;
bool g_walkWait06AfterTurn = false;
bool g_walkGot06AfterTurn = false;
bool g_walkStuckFrozen = false;
bool g_walkCrossedWaypoint = false;
uint64_t g_walkCrossedRouteId = 0;
uint16_t g_walkPrevReal06X = 0;
uint16_t g_walkPrevReal06Z = 0;
bool g_walkHasPrevReal06 = false;
uint64_t g_walkPrevReal06RouteId = 0;
size_t g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
uint32_t g_walkTurnsSinceProgress = 0;
uint64_t g_walkLastProgressCheckTick = 0;
uint64_t g_walkApproachTapCooldownUntil = 0;
uint64_t g_walkStopSettleUntilTick = 0;
uint64_t g_lastWalkStopTick = 0;
uint16_t g_walkPrevMyX = 0;
uint16_t g_walkPrevMyZ = 0;
bool g_walkPendingCalib = false;
bool g_walkTurnWithW = false;
double g_walkTurnErrSign = 1.0;
uint32_t g_walkCalibCount = 0;
uint16_t g_walkSampleX = 0;
uint16_t g_walkSampleZ = 0;
bool g_walkHasSample = false;
double g_walkBestDist = 1e9;
uint64_t g_walkLastProgressTick = 0;
int g_walkStuckCount = 0;
int g_walkRecoveryStage = 0;
int g_walkSkipCount = 0;
uint64_t g_walkRecoveryUntilTick = 0;
int g_walkRecoverySubPhase = 0;
bool g_walkStrafeLeft = true;
std::vector<Waypoint> g_walkPath;
size_t g_walkPathIdx = 0;
uint16_t g_oppGoalX = 0;
uint16_t g_oppGoalZ = 0;
static uint32_t g_oppFinalReplanCount = 0;
static uint64_t g_oppLastFinalReplanTick = 0;
static size_t   g_lastDiagPassedNodeIdx = static_cast<size_t>(-1);
static uint64_t g_lastDiagPassedNodeTick = 0;
static uint64_t g_walkRouteId = 0;
static uint64_t g_diagPrevTurnTick = 0;
static int      g_diagPrevTurnDir = 0;
static uint32_t g_diagOscReversals = 0;
static uint64_t g_diagLastOscLogTick = 0;
static uint64_t g_diagPrevTurnRouteId = 0;
static size_t   g_diagPrevTurnIdx = static_cast<size_t>(-1);
static uint32_t g_diagSpin180Count = 0;

struct NavStuckPoint {
    int row = 0;
    int col = 0;
    uint64_t tick = 0;
};

struct NavCachedRoute {
    int startGridR = 0;
    int startGridC = 0;
    int goalR = 0;
    int goalC = 0;
    std::vector<std::pair<int, int>> path;
};

bool IsDiagEnabled();
void EnqueueDiagLine(const char* line);
void LogDiagStuckPointRecord(uint64_t now, int gridRow, int gridCol, size_t activeCount, size_t maxCount, bool isFull, bool rejected, const char* reason);
void LogDiagReplan(uint64_t now, const char* reason, uint64_t oldRouteId, uint64_t newRouteId, size_t nodeCount, bool fromCache);

struct MoradonNavMap {
    static constexpr int W = 1000;
    static constexpr int H = 1000;
    static constexpr int N = W * H;
    static constexpr int WALL_DIST_PX = 15;
    static constexpr float WALL_PENALTY = 15.0f;
    static constexpr int STUCK_RADIUS_PX = 7;
    static constexpr float STUCK_PENALTY = 60.0f;
    static constexpr uint64_t STUCK_TTL_MS = 600000ULL;
    static constexpr size_t STUCK_MAX = 30;
    static constexpr size_t ROUTE_CACHE_MAX = 48;
    static constexpr int ROUTE_GRID = 40;
    static constexpr int ROUTE_REUSE_MAX_D2 = 48 * 48;

    bool loaded = false;
    bool lastPathFromCache = false;
    std::vector<uint8_t> walk;
    std::vector<uint8_t> red;
    std::vector<float> basePenalty;
    std::vector<float> stuckGrid;
    std::vector<NavStuckPoint> stuckPoints;
    std::deque<NavCachedRoute> routeCache;

    std::vector<float> astarG;
    std::vector<int32_t> astarParent;
    std::vector<uint32_t> astarStamp;
    std::vector<uint32_t> astarClosedStamp;
    uint32_t curStamp = 0;

    static void WorldToGrid(uint16_t x, uint16_t z, int& row, int& col) {
        col = std::clamp(static_cast<int>(llround(static_cast<double>(x) / 10.0)), 0, W - 1);
        row = std::clamp(H - static_cast<int>(llround(static_cast<double>(z) / 10.0)), 0, H - 1);
    }

    static void GridToWorld(int row, int col, uint16_t& x, uint16_t& z) {
        x = static_cast<uint16_t>(std::clamp(col * 10, 0, 10000));
        z = static_cast<uint16_t>(std::clamp((H - row) * 10, 0, 10000));
    }

    static void Dt1D(const float* f, int n, float* d, int* v, float* z) {
        int k = 0;
        v[0] = 0;
        z[0] = -1e18f;
        z[1] = 1e18f;
        for (int q = 1; q < n; ++q) {
            float s = 0.0f;
            while (true) {
                int r = v[k];
                s = ((f[q] + static_cast<float>(q * q)) - (f[r] + static_cast<float>(r * r))) /
                    static_cast<float>(2 * q - 2 * r);
                if (s <= z[k]) {
                    --k;
                    if (k < 0) { k = 0; break; }
                } else {
                    break;
                }
            }
            ++k;
            v[k] = q;
            z[k] = s;
            z[k + 1] = 1e18f;
        }
        k = 0;
        for (int q = 0; q < n; ++q) {
            while (z[k + 1] < static_cast<float>(q)) ++k;
            int dx = q - v[k];
            d[q] = static_cast<float>(dx * dx) + f[v[k]];
        }
    }

    void ComputeBasePenalty() {
        basePenalty.assign(N, 0.0f);
        std::vector<float> grid(N, 1e9f);
        bool anyRed = false;
        for (int i = 0; i < N; ++i) {
            if (red[i]) {
                grid[i] = 0.0f;
                anyRed = true;
            }
        }
        if (!anyRed) return;

        std::vector<float> fCol(H), dCol(H);
        std::vector<int> v(std::max(W, H));
        std::vector<float> z(std::max(W, H) + 1);
        for (int x = 0; x < W; ++x) {
            for (int y = 0; y < H; ++y) fCol[y] = grid[y * W + x];
            Dt1D(fCol.data(), H, dCol.data(), v.data(), z.data());
            for (int y = 0; y < H; ++y) grid[y * W + x] = dCol[y];
        }
        std::vector<float> fRow(W), dRow(W);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) fRow[x] = grid[y * W + x];
            Dt1D(fRow.data(), W, dRow.data(), v.data(), z.data());
            for (int x = 0; x < W; ++x) {
                float dist = sqrtf(std::max(0.0f, dRow[x]));
                float prox = std::clamp((static_cast<float>(WALL_DIST_PX) - dist) / static_cast<float>(WALL_DIST_PX), 0.0f, 1.0f);
                basePenalty[y * W + x] = WALL_PENALTY * prox * prox;
            }
        }
    }

    bool LoadFromFile(const wchar_t* path) {
        Gdiplus::Bitmap bmp(path);
        if (bmp.GetLastStatus() != Gdiplus::Ok) return false;
        if (bmp.GetWidth() != W || bmp.GetHeight() != H) return false;

        Gdiplus::Rect rc(0, 0, W, H);
        Gdiplus::BitmapData bd{};
        if (bmp.LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat24bppRGB, &bd) != Gdiplus::Ok) {
            return false;
        }
        walk.assign(N, 0);
        red.assign(N, 0);
        const uint8_t* scan0 = static_cast<const uint8_t*>(bd.Scan0);
        for (int y = 0; y < H; ++y) {
            const uint8_t* rowPtr = scan0 + y * bd.Stride;
            for (int x = 0; x < W; ++x) {
                uint8_t b = rowPtr[x * 3 + 0];
                uint8_t g = rowPtr[x * 3 + 1];
                uint8_t r = rowPtr[x * 3 + 2];
                int idx = y * W + x;
                if (b == 0 && g >= 250 && r == 0) walk[idx] = 1;
                if (b == 0 && g == 0 && r >= 250) red[idx] = 1;
            }
        }
        bmp.UnlockBits(&bd);
        ComputeBasePenalty();
        astarG.assign(N, 1e18f);
        astarParent.assign(N, -1);
        astarStamp.assign(N, 0);
        astarClosedStamp.assign(N, 0);
        curStamp = 0;
        routeCache.clear();
        stuckPoints.clear();
        loaded = true;
        return true;
    }

    bool LoadDefault(const wchar_t* exeDir) {
        wchar_t cand[MAX_PATH]{};
        if (exeDir && exeDir[0]) {
            swprintf_s(cand, L"%smodified_map.png", exeDir);
            if (LoadFromFile(cand)) return true;
            swprintf_s(cand, L"%s..\\modified_map.png", exeDir);
            if (LoadFromFile(cand)) return true;
        }
        for (const wchar_t* envName : { L"APPDATA", L"LOCALAPPDATA" }) {
            wchar_t envDir[MAX_PATH]{};
            DWORD n = GetEnvironmentVariableW(envName, envDir, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                swprintf_s(cand, L"%s\\Ko4FunPazarSC\\modified_map.png", envDir);
                if (LoadFromFile(cand)) return true;
            }
        }
        return false;
    }

    std::pair<int, int> NearestGreenPoint(int row, int col) const {
        row = std::clamp(row, 0, H - 1);
        col = std::clamp(col, 0, W - 1);
        if (!loaded || walk[row * W + col]) return { row, col };

        static const int dr[4] = { -1, 1, 0, 0 };
        static const int dc[4] = { 0, 0, -1, 1 };
        static std::vector<uint32_t> visStamp;
        static uint32_t bfsStamp = 0;
        if (visStamp.size() != static_cast<size_t>(N)) visStamp.assign(N, 0);
        if (++bfsStamp == 0) {
            std::fill(visStamp.begin(), visStamp.end(), 0);
            bfsStamp = 1;
        }
        std::deque<int> q;
        int startIdx = row * W + col;
        visStamp[startIdx] = bfsStamp;
        q.push_back(startIdx);
        int checked = 0;
        while (!q.empty() && checked < 60000) {
            int cur = q.front();
            q.pop_front();
            ++checked;
            int cy = cur / W, cx = cur % W;
            for (int k = 0; k < 4; ++k) {
                int ny = cy + dr[k], nx = cx + dc[k];
                if (ny < 0 || ny >= H || nx < 0 || nx >= W) continue;
                int nidx = ny * W + nx;
                if (visStamp[nidx] == bfsStamp) continue;
                if (walk[nidx]) return { ny, nx };
                visStamp[nidx] = bfsStamp;
                q.push_back(nidx);
            }
        }
        return { row, col };
    }

    void RebuildStuckGrid() {
        if (stuckPoints.empty()) {
            if (!stuckGrid.empty()) std::fill(stuckGrid.begin(), stuckGrid.end(), 0.0f);
            return;
        }
        if (stuckGrid.size() != static_cast<size_t>(N)) stuckGrid.assign(N, 0.0f);
        else std::fill(stuckGrid.begin(), stuckGrid.end(), 0.0f);
        constexpr int r2 = STUCK_RADIUS_PX * STUCK_RADIUS_PX;
        for (const auto& sp : stuckPoints) {
            int r0 = std::max(0, sp.row - STUCK_RADIUS_PX);
            int r1 = std::min(H - 1, sp.row + STUCK_RADIUS_PX);
            int c0 = std::max(0, sp.col - STUCK_RADIUS_PX);
            int c1 = std::min(W - 1, sp.col + STUCK_RADIUS_PX);
            for (int r = r0; r <= r1; ++r) {
                int dy = r - sp.row;
                for (int c = c0; c <= c1; ++c) {
                    int dx = c - sp.col;
                    if (dy * dy + dx * dx <= r2) {
                        stuckGrid[r * W + c] += STUCK_PENALTY;
                    }
                }
            }
        }
    }

    void PruneStuckPoints(uint64_t now) {
        size_t before = stuckPoints.size();
        stuckPoints.erase(
            std::remove_if(stuckPoints.begin(), stuckPoints.end(),
                [now](const NavStuckPoint& s) { return now - s.tick >= STUCK_TTL_MS; }),
            stuckPoints.end());
        if (stuckPoints.size() != before) RebuildStuckGrid();
    }

    bool IsRouteNearStuck(const std::vector<std::pair<int, int>>& path) const {
        if (path.empty() || stuckPoints.empty()) return false;
        constexpr int r2 = STUCK_RADIUS_PX * STUCK_RADIUS_PX;
        for (const auto& pt : path) {
            for (const auto& sp : stuckPoints) {
                int dy = pt.first - sp.row;
                int dx = pt.second - sp.col;
                if (dy * dy + dx * dx <= r2) return true;
            }
        }
        return false;
    }

    void RecordStuckPoint(uint16_t myX, uint16_t myZ, const std::vector<Waypoint>& walkPath, size_t pathIdx, uint64_t now) {
        if (!loaded) {
            if (IsDiagEnabled()) {
                LogDiagStuckPointRecord(now, -1, -1, stuckPoints.size(), STUCK_MAX, false, true, "MAP_NOT_LOADED");
            }
            return;
        }
        int py = 0, px = 0;
        WorldToGrid(myX, myZ, py, px);
        int ny = py, nx = px;
        for (size_t i = pathIdx; i < walkPath.size(); ++i) {
            int qy = 0, qx = 0;
            WorldToGrid(walkPath[i].x, walkPath[i].z, qy, qx);
            int d2 = (qy - py) * (qy - py) + (qx - px) * (qx - px);
            if (d2 >= 16) {
                ny = qy;
                nx = qx;
                break;
            }
        }
        if (ny == py && nx == px && pathIdx < walkPath.size()) {
            int qy = 0, qx = 0;
            WorldToGrid(walkPath[pathIdx].x, walkPath[pathIdx].z, qy, qx);
            double dy = static_cast<double>(qy - py), dx = static_cast<double>(qx - px);
            double len = hypot(dy, dx);
            if (len > 0.5) {
                ny = std::clamp(py + static_cast<int>(llround(dy / len * 4.0)), 0, H - 1);
                nx = std::clamp(px + static_cast<int>(llround(dx / len * 4.0)), 0, W - 1);
            }
        }
        const bool wasFullBeforeAdd = (stuckPoints.size() >= STUCK_MAX);
        stuckPoints.push_back({ ny, nx, now });
        bool evictedOld = false;
        if (stuckPoints.size() > STUCK_MAX) {
            stuckPoints.erase(stuckPoints.begin(), stuckPoints.begin() + static_cast<ptrdiff_t>(stuckPoints.size() - STUCK_MAX));
            evictedOld = true;
        }
        RebuildStuckGrid();
        constexpr int r2 = STUCK_RADIUS_PX * STUCK_RADIUS_PX;
        routeCache.erase(
            std::remove_if(routeCache.begin(), routeCache.end(),
                [this, py, px, ny, nx, r2](const NavCachedRoute& rc) {
                    if (IsRouteNearStuck(rc.path)) return true;
                    for (const auto& pt : rc.path) {
                        int dy1 = pt.first - ny, dx1 = pt.second - nx;
                        if (dy1 * dy1 + dx1 * dx1 <= r2) return true;
                        int dy2 = pt.first - py, dx2 = pt.second - px;
                        if (dy2 * dy2 + dx2 * dx2 <= r2) return true;
                    }
                    return false;
                }),
            routeCache.end());
        if (IsDiagEnabled()) {
            LogDiagStuckPointRecord(now, ny, nx, stuckPoints.size(), STUCK_MAX, (wasFullBeforeAdd || evictedOld), false, "OK");
        }
    }

    float StuckPenaltyAt(int r, int c) const {
        if (stuckPoints.empty() || stuckGrid.empty()) return 0.0f;
        return stuckGrid[r * W + c];
    }

    bool RunAStar(int sr, int sc, int gr, int gc, std::vector<std::pair<int, int>>& outPath) {
        outPath.clear();
        if (!loaded) return false;
        if (!walk[sr * W + sc] || !walk[gr * W + gc]) return false;
        if (sr == gr && sc == gc) {
            outPath.push_back({ sr, sc });
            return true;
        }

        ++curStamp;
        if (curStamp == 0) {
            std::fill(astarStamp.begin(), astarStamp.end(), 0);
            std::fill(astarClosedStamp.begin(), astarClosedStamp.end(), 0);
            curStamp = 1;
        }
        const uint32_t stamp = curStamp;

        static constexpr float kSq2 = 1.41421356f;
        static constexpr int dr[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };
        static constexpr int dc[8] = { 1, 0, -1, 0, 1, -1, 1, -1 };
        static constexpr float dcost[8] = { 1.0f, 1.0f, 1.0f, 1.0f, kSq2, kSq2, kSq2, kSq2 };

        auto hcost = [gr, gc](int y, int x) -> float {
            int dy = std::abs(y - gr);
            int dx = std::abs(x - gc);
            return static_cast<float>(dx + dy) + (kSq2 - 2.0f) * static_cast<float>(std::min(dx, dy));
        };

        struct Node {
            float f;
            float g;
            int idx;
            bool operator>(const Node& o) const { return f > o.f; }
        };

        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;
        int sIdx = sr * W + sc;
        int gIdx = gr * W + gc;
        astarStamp[sIdx] = stamp;
        astarG[sIdx] = 0.0f;
        astarParent[sIdx] = -1;
        pq.push({ hcost(sr, sc), 0.0f, sIdx });

        constexpr int kMaxAStarExpansions = 150000;
        int expansions = 0;
        while (!pq.empty() && expansions < kMaxAStarExpansions) {
            Node top = pq.top();
            pq.pop();
            int cur = top.idx;
            if (astarClosedStamp[cur] == stamp) continue;
            ++expansions;
            if (cur == gIdx) {
                int p = cur;
                while (p != -1) {
                    outPath.push_back({ p / W, p % W });
                    if (p == sIdx) break;
                    p = astarParent[p];
                }
                std::reverse(outPath.begin(), outPath.end());
                return !outPath.empty();
            }
            astarClosedStamp[cur] = stamp;
            int cy = cur / W, cx = cur % W;
            float gcNow = top.g;
            for (int k = 0; k < 8; ++k) {
                int ny = cy + dr[k], nx = cx + dc[k];
                if (ny < 0 || ny >= H || nx < 0 || nx >= W) continue;
                int n = ny * W + nx;
                if (!walk[n] || astarClosedStamp[n] == stamp) continue;
                if (k >= 4 && (!walk[cy * W + nx] || !walk[ny * W + cx])) continue;
                float pen = basePenalty[n] + StuckPenaltyAt(ny, nx);
                float ng = gcNow + dcost[k] * (1.0f + pen);
                if (astarStamp[n] != stamp || ng < astarG[n]) {
                    astarStamp[n] = stamp;
                    astarG[n] = ng;
                    astarParent[n] = cur;
                    pq.push({ ng + hcost(ny, nx), ng, n });
                }
            }
        }
        return false;
    }

    bool IsLineClearSafe(int r0, int c0, int r1, int c1, float maxPen) const {
        int steps = std::max(std::abs(r1 - r0), std::abs(c1 - c0)) * 2;
        if (steps < 1) steps = 1;
        for (int s = 0; s <= steps; ++s) {
            int r = static_cast<int>(llround(static_cast<double>(r0) + static_cast<double>(r1 - r0) * static_cast<double>(s) / static_cast<double>(steps)));
            int c = static_cast<int>(llround(static_cast<double>(c0) + static_cast<double>(c1 - c0) * static_cast<double>(s) / static_cast<double>(steps)));
            if (r < 0 || r >= H || c < 0 || c >= W) return false;
            int idx = r * W + c;
            if (!walk[idx] || red[idx]) return false;
            if (basePenalty[idx] > maxPen) return false;
            if (StuckPenaltyAt(r, c) > 0.0f) return false;
        }
        return true;
    }

    void SmoothPath(const std::vector<std::pair<int, int>>& raw, std::vector<std::pair<int, int>>& out) const {
        out.clear();
        if (raw.empty()) return;
        out.push_back(raw.front());
        size_t i = 0;
        while (i + 1 < raw.size()) {
            size_t j = std::min(raw.size() - 1, i + 120);
            float pI = basePenalty[raw[i].first * W + raw[i].second];
            while (j > i + 1) {
                float pJ = basePenalty[raw[j].first * W + raw[j].second];
                float maxPen = std::max(3.5f, std::max(pI, pJ) + 1.5f);
                if (IsLineClearSafe(raw[i].first, raw[i].second, raw[j].first, raw[j].second, maxPen)) {
                    break;
                }
                --j;
            }
            out.push_back(raw[j]);
            i = j;
        }
    }

    bool FindGridPath(int startR, int startC, int goalR, int goalC, std::vector<std::pair<int, int>>& outPath, uint64_t now) {
        outPath.clear();
        lastPathFromCache = false;
        if (!loaded) return false;
        PruneStuckPoints(now);
        auto sPt = NearestGreenPoint(startR, startC);
        auto gPt = NearestGreenPoint(goalR, goalC);
        int sr = sPt.first, sc = sPt.second;
        int gr = gPt.first, gc = gPt.second;

        // Check route cache (verify line-of-sight from current start so we never cut through a wall)
        int sGridR = sr / ROUTE_GRID, sGridC = sc / ROUTE_GRID;
        float startPen = basePenalty[sr * W + sc];
        float reuseMaxPen = std::max(3.5f, startPen + 1.5f);
        for (const auto& rc : routeCache) {
            if (rc.goalR != gr || rc.goalC != gc) continue;
            if (rc.path.empty()) continue;
            int bestD2 = INT_MAX;
            size_t bestI = 0;
            for (size_t i = 0; i < rc.path.size(); ++i) {
                int dy = rc.path[i].first - sr;
                int dx = rc.path[i].second - sc;
                int d2 = dy * dy + dx * dx;
                if (d2 < bestD2) { bestD2 = d2; bestI = i; }
            }
            if (bestD2 <= ROUTE_REUSE_MAX_D2) {
                std::vector<std::pair<int, int>> trimmed(rc.path.begin() + static_cast<ptrdiff_t>(bestI), rc.path.end());
                if (!IsRouteNearStuck(trimmed) &&
                    IsLineClearSafe(sr, sc, trimmed[0].first, trimmed[0].second, reuseMaxPen)) {
                    outPath = std::move(trimmed);
                    lastPathFromCache = true;
                    return true;
                }
            }
        }

        if (!RunAStar(sr, sc, gr, gc, outPath)) return false;

        if (!outPath.empty()) {
            routeCache.push_back({ sGridR, sGridC, gr, gc, outPath });
            while (routeCache.size() > ROUTE_CACHE_MAX) routeCache.pop_front();
        }
        return true;
    }

    void FindPathWorld(uint16_t startX, uint16_t startZ, uint16_t goalX, uint16_t goalZ,
                       std::vector<Waypoint>& outWorld, uint64_t now) {
        outWorld.clear();
        lastPathFromCache = false;
        if (!loaded) {
            outWorld.push_back({ goalX, goalZ });
            return;
        }
        int sr = 0, sc = 0, gr = 0, gc = 0;
        WorldToGrid(startX, startZ, sr, sc);
        WorldToGrid(goalX, goalZ, gr, gc);
        std::vector<std::pair<int, int>> rawGrid, smoothGrid;
        if (!FindGridPath(sr, sc, gr, gc, rawGrid, now) || rawGrid.empty()) {
            outWorld.push_back({ goalX, goalZ });
            return;
        }
        SmoothPath(rawGrid, smoothGrid);
        int lastR = smoothGrid[0].first;
        int lastC = smoothGrid[0].second;
        for (size_t i = 0; i < smoothGrid.size(); ++i) {
            if (i == 0 && smoothGrid.size() >= 2) continue;
            uint16_t wx = 0, wz = 0;
            GridToWorld(smoothGrid[i].first, smoothGrid[i].second, wx, wz);
            if (i + 1 < smoothGrid.size()) {
                double d0 = hypot(static_cast<double>(wx) - static_cast<double>(startX),
                                  static_cast<double>(wz) - static_cast<double>(startZ));
                double dPrev = outWorld.empty() ? 1e9 :
                    hypot(static_cast<double>(wx) - static_cast<double>(outWorld.back().x),
                          static_cast<double>(wz) - static_cast<double>(outWorld.back().z));
                if (d0 < 10.0 || dPrev < 20.0) {
                    float maxPen = std::max(3.5f, basePenalty[lastR * W + lastC] + 1.5f);
                    if (IsLineClearSafe(lastR, lastC, smoothGrid[i + 1].first, smoothGrid[i + 1].second, maxPen)) {
                        continue;
                    }
                }
            }
            outWorld.push_back({ wx, wz });
            lastR = smoothGrid[i].first;
            lastC = smoothGrid[i].second;
        }
        if (outWorld.empty()) {
            outWorld.push_back({ goalX, goalZ });
        } else {
            outWorld.back() = { goalX, goalZ };
        }
    }

    double EstimateWallDistGrid(uint16_t wx, uint16_t wz) const {
        if (!loaded || red.empty() || walk.empty()) return -1.0;
        int r = 0, c = 0;
        WorldToGrid(wx, wz, r, c);
        constexpr int kSearchR = 20;
        int bestD2 = INT_MAX;
        const int r0 = std::max(0, r - kSearchR);
        const int r1 = std::min(H - 1, r + kSearchR);
        const int c0 = std::max(0, c - kSearchR);
        const int c1 = std::min(W - 1, c + kSearchR);
        for (int y = r0; y <= r1; ++y) {
            const int dy = y - r;
            const int rowOff = y * W;
            for (int x = c0; x <= c1; ++x) {
                const int cellIdx = rowOff + x;
                if (red[cellIdx] || !walk[cellIdx]) {
                    const int dx = x - c;
                    const int d2 = dy * dy + dx * dx;
                    if (d2 < bestD2) bestD2 = d2;
                }
            }
        }
        if (bestD2 == INT_MAX) return static_cast<double>(kSearchR + 1);
        return std::sqrt(static_cast<double>(bestD2));
    }
};

MoradonNavMap g_navMap;

inline void FindMerchantApproachPoint(uint16_t merchantX, uint16_t merchantZ,
                                      uint16_t fromX, uint16_t fromZ,
                                      uint16_t& outX, uint16_t& outZ,
                                      uint16_t avoidX = 0, uint16_t avoidZ = 0,
                                      bool hasAvoid = false) {
    outX = merchantX;
    outZ = merchantZ;
    const double baseAng = atan2(static_cast<double>(fromZ) - static_cast<double>(merchantZ),
                                 static_cast<double>(fromX) - static_cast<double>(merchantX));
    static constexpr double kAngleOffsets[8] = {
        0.0, 0.45, -0.45, 0.90, -0.90, 1.57, -1.57, 3.14159265
    };
    static constexpr double kRadii[2] = {
        walkcfg::kApproachMinDistRaw, walkcfg::kApproachMaxDistRaw
    };

    if (!g_navMap.loaded) {
        if (hasAvoid) {
            const double altAng = baseAng + 0.90;
            const long long cx = std::clamp(llround(static_cast<double>(merchantX) + cos(altAng) * walkcfg::kApproachMinDistRaw), 0LL, 10000LL);
            const long long cz = std::clamp(llround(static_cast<double>(merchantZ) + sin(altAng) * walkcfg::kApproachMinDistRaw), 0LL, 10000LL);
            if (std::hypot(static_cast<double>(cx) - static_cast<double>(avoidX),
                           static_cast<double>(cz) - static_cast<double>(avoidZ)) >= 10.0) {
                outX = static_cast<uint16_t>(cx);
                outZ = static_cast<uint16_t>(cz);
            }
        }
        return;
    }

    double bestScore = 1e18;
    bool found = false;
    uint16_t bestX = merchantX;
    uint16_t bestZ = merchantZ;

    for (double rad : kRadii) {
        for (double off : kAngleOffsets) {
            const double ang = baseAng + off;
            const long long cx = llround(static_cast<double>(merchantX) + cos(ang) * rad);
            const long long cz = llround(static_cast<double>(merchantZ) + sin(ang) * rad);
            if (cx < 0 || cx > 10000 || cz < 0 || cz > 10000) continue;

            int r = 0, c = 0;
            MoradonNavMap::WorldToGrid(static_cast<uint16_t>(cx), static_cast<uint16_t>(cz), r, c);
            const int idx = r * MoradonNavMap::W + c;
            if (!g_navMap.walk[idx] || g_navMap.red[idx]) continue;

            const double pen = static_cast<double>(g_navMap.basePenalty[idx] + g_navMap.StuckPenaltyAt(r, c));
            const double dFrom = std::hypot(static_cast<double>(cx) - static_cast<double>(fromX),
                                            static_cast<double>(cz) - static_cast<double>(fromZ));
            double avoidPen = 0.0;
            if (hasAvoid) {
                const double dAvoid = std::hypot(static_cast<double>(cx) - static_cast<double>(avoidX),
                                                 static_cast<double>(cz) - static_cast<double>(avoidZ));
                if (dAvoid < 12.0) {
                    avoidPen = 500.0 + (12.0 - dAvoid) * 20.0;
                }
            }
            const double score = pen * 25.0 + fabs(off) * 18.0 + dFrom * 0.05 + avoidPen;
            if (score < bestScore) {
                bestScore = score;
                bestX = static_cast<uint16_t>(cx);
                bestZ = static_cast<uint16_t>(cz);
                found = true;
            }
        }
    }

    if (found) {
        outX = bestX;
        outZ = bestZ;
    }
}

inline void DecimateWalkPath(std::vector<Waypoint>& path) {
    if (path.size() <= 2) return;

    std::vector<Waypoint> out;
    out.reserve(path.size());
    out.push_back(path.front());

    for (size_t i = 1; i + 1 < path.size(); ++i) {
        const Waypoint& prev = out.back();
        const Waypoint& cur  = path[i];
        const Waypoint& nxt  = path[i + 1];

        const double v1x = static_cast<double>(cur.x) - static_cast<double>(prev.x);
        const double v1z = static_cast<double>(cur.z) - static_cast<double>(prev.z);
        const double v2x = static_cast<double>(nxt.x) - static_cast<double>(cur.x);
        const double v2z = static_cast<double>(nxt.z) - static_cast<double>(cur.z);
        const double len1 = hypot(v1x, v1z);
        const double len2 = hypot(v2x, v2z);

        bool drop = false;
        if (len1 < walkcfg::kDecimateMinSegRaw) {
            drop = true;
        } else if (len2 > 1.0) {
            const double turn = fabs(WrapPi(atan2(v2x, v2z) - atan2(v1x, v1z)));
            if (turn <= walkcfg::kDecimateCollinearRad) {
                drop = true;
            }
        }

        if (drop && g_navMap.loaded) {
            int r0 = 0, c0 = 0, r1 = 0, c1 = 0;
            MoradonNavMap::WorldToGrid(prev.x, prev.z, r0, c0);
            MoradonNavMap::WorldToGrid(nxt.x, nxt.z, r1, c1);
            const float maxPen = std::max(3.5f, g_navMap.basePenalty[r0 * MoradonNavMap::W + c0] + 1.5f);
            if (!g_navMap.IsLineClearSafe(r0, c0, r1, c1, maxPen)) {
                drop = false;
            }
        }

        if (!drop) {
            out.push_back(cur);
        }
    }

    out.push_back(path.back());
    path.swap(out);
}

inline double ClosestDistSqPointToSeg(double ax, double az, double bx, double bz,
                                      double px, double pz, double* outT = nullptr) {
    const double abx = bx - ax;
    const double abz = bz - az;
    const double lenSq = abx * abx + abz * abz;
    double t = 0.0;
    if (lenSq > 1e-6) {
        t = std::clamp(((px - ax) * abx + (pz - az) * abz) / lenSq, 0.0, 1.0);
    }
    if (outT) *outT = t;
    const double cx = ax + t * abx;
    const double cz = az + t * abz;
    const double dx = px - cx;
    const double dz = pz - cz;
    return dx * dx + dz * dz;
}

struct PassedNodeEval {
    bool   passed      = false;
    double t           = 0.0;
    double lateralDist = 1e9;
    double segLen      = 0.0;
};

inline PassedNodeEval EvaluatePassedNode(const Waypoint& node, const Waypoint& next,
                                         double px, double pz) {
    PassedNodeEval ev;
    const double nodeX = static_cast<double>(node.x);
    const double nodeZ = static_cast<double>(node.z);
    const double segX = static_cast<double>(next.x) - nodeX;
    const double segZ = static_cast<double>(next.z) - nodeZ;
    const double segLenSq = segX * segX + segZ * segZ;
    if (segLenSq <= 1e-6) return ev;

    const double segLen = std::sqrt(segLenSq);
    const double playerFromNodeX = px - nodeX;
    const double playerFromNodeZ = pz - nodeZ;
    const double passedDot = playerFromNodeX * segX + playerFromNodeZ * segZ;
    const double t = passedDot / segLenSq;
    // Compute true perpendicular distance to the corridor ray when past next (t > 1.0) instead of clamping to nxtSub
    const double perpDist = std::fabs(playerFromNodeX * segZ - playerFromNodeZ * segX) / segLen;
    const double overshootDist = (t > 1.0) ? ((t - 1.0) * segLen) : 0.0;
    double lateralDist = perpDist;
    if (t <= 0.0) {
        lateralDist = std::hypot(playerFromNodeX, playerFromNodeZ);
    }

    ev.t = t;
    ev.lateralDist = lateralDist;
    ev.segLen = segLen;
    const double distToNode = std::hypot(playerFromNodeX, playerFromNodeZ);
    ev.passed = (passedDot > 0.0 && t > 0.0 &&
                 overshootDist <= 160.0 &&
                 lateralDist <= walkcfg::kPassedNodeMaxLateralRaw &&
                 (t >= 0.30 || distToNode <= 36.0));
    return ev;
}

inline void SelectLookaheadPoint(const std::vector<Waypoint>& path, size_t pathIdx,
                                 double effX, double effZ,
                                 uint16_t fallbackX, uint16_t fallbackZ,
                                 double& outX, double& outZ,
                                 bool* outPassedNode = nullptr,
                                 double* outPassedT = nullptr,
                                 double* outPassedLateral = nullptr) {
    if (outPassedNode) *outPassedNode = false;
    if (outPassedT) *outPassedT = 0.0;
    if (outPassedLateral) *outPassedLateral = 0.0;

    outX = static_cast<double>(fallbackX);
    outZ = static_cast<double>(fallbackZ);
    if (path.empty() || pathIdx >= path.size()) return;

    const Waypoint& curSub = path[pathIdx];
    outX = static_cast<double>(curSub.x);
    outZ = static_cast<double>(curSub.z);

    if (pathIdx + 1 >= path.size()) return;

    const Waypoint& nxtSub = path[pathIdx + 1];
    const PassedNodeEval passEv = EvaluatePassedNode(curSub, nxtSub, effX, effZ);

    if (passEv.passed) {
        // Ilk node geride kalmis ve oyuncu segment koridorunda (lateral <= 45 raw):
        // 180 derece sahte kose / corner brake UYGULAMA, ileri lookahead sec.
        if (outPassedNode) *outPassedNode = true;
        if (outPassedT) *outPassedT = passEv.t;
        if (outPassedLateral) *outPassedLateral = passEv.lateralDist;

        const double segX = static_cast<double>(nxtSub.x) - static_cast<double>(curSub.x);
        const double segZ = static_cast<double>(nxtSub.z) - static_cast<double>(curSub.z);
        const double alongDist = std::clamp(passEv.t, 0.0, 1.0) * passEv.segLen;
        const double targetAlong = std::min(passEv.segLen, alongDist + walkcfg::kLookaheadRadiusRaw);
        if (targetAlong < passEv.segLen - 1.0) {
            outX = static_cast<double>(curSub.x) + (segX / passEv.segLen) * targetAlong;
            outZ = static_cast<double>(curSub.z) + (segZ / passEv.segLen) * targetAlong;
        } else {
            outX = static_cast<double>(nxtSub.x);
            outZ = static_cast<double>(nxtSub.z);
            if (pathIdx + 2 < path.size()) {
                const Waypoint& thirdSub = path[pathIdx + 2];
                const double remLook = std::max(0.0, walkcfg::kLookaheadRadiusRaw - (passEv.segLen - alongDist));
                const double s2X = static_cast<double>(thirdSub.x) - static_cast<double>(nxtSub.x);
                const double s2Z = static_cast<double>(thirdSub.z) - static_cast<double>(nxtSub.z);
                const double s2Len = std::hypot(s2X, s2Z);
                if (remLook > 1.0 && s2Len > 1.0) {
                    const double turnAng2 = fabs(WrapPi(atan2(s2X, s2Z) - atan2(segX, segZ)));
                    if (turnAng2 <= walkcfg::kLookaheadMaxTurnRad) {
                        const double adv2 = std::min(s2Len, remLook);
                        outX = static_cast<double>(nxtSub.x) + (s2X / s2Len) * adv2;
                        outZ = static_cast<double>(nxtSub.z) + (s2Z / s2Len) * adv2;
                    }
                }
            }
        }
        return;
    }

    const double inX = static_cast<double>(curSub.x) - effX;
    const double inZ = static_cast<double>(curSub.z) - effZ;
    const double estDist = std::hypot(inX, inZ);
    if (estDist > walkcfg::kLookaheadRadiusRaw) return;

    const double segX = static_cast<double>(nxtSub.x) - static_cast<double>(curSub.x);
    const double segZ = static_cast<double>(nxtSub.z) - static_cast<double>(curSub.z);
    const double segLen = std::hypot(segX, segZ);
    if (segLen <= 1.0) return;

    const double turnAng = (estDist > 5.0)
        ? fabs(WrapPi(atan2(segX, segZ) - atan2(inX, inZ)))
        : 0.0;
    if (turnAng > walkcfg::kLookaheadMaxTurnRad) return;

    const double adv = std::min(segLen, walkcfg::kLookaheadRadiusRaw - estDist);
    outX = static_cast<double>(curSub.x) + (segX / segLen) * adv;
    outZ = static_cast<double>(curSub.z) + (segZ / segLen) * adv;
}

void PlanWalkPath(uint16_t startX, uint16_t startZ, uint16_t goalX, uint16_t goalZ, const char* reason = "UNKNOWN") {
    const uint64_t nowPlan = GetTickCount64();
    const uint64_t oldRouteId = g_walkRouteId;
    g_navMap.FindPathWorld(startX, startZ, goalX, goalZ, g_walkPath, nowPlan);
    DecimateWalkPath(g_walkPath);
    ++g_walkRouteId;
    g_walkPathIdx = 0;
    g_walkCrossedWaypoint = false;
    g_walkCrossedRouteId = 0;
    g_walkHasPrevReal06 = false;
    g_walkPrevReal06RouteId = 0;
    g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
    g_walkTurnsSinceProgress = 0;
    g_lastDiagPassedNodeIdx = static_cast<size_t>(-1);
    if (!g_walkPath.empty()) {
        g_walkTargetX = g_walkPath[0].x;
        g_walkTargetZ = g_walkPath[0].z;
    } else {
        g_walkTargetX = goalX;
        g_walkTargetZ = goalZ;
    }
    if (IsDiagEnabled()) {
        LogDiagReplan(nowPlan, reason, oldRouteId, g_walkRouteId, g_walkPath.size(), g_navMap.lastPathFromCache);
    }
}
HWND g_gameHwnd = nullptr;
bool g_jsonDirty = false;
uint64_t g_jsonDirtyGen = 0;
uint64_t g_jsonInFlightGen = 0;
uint64_t g_lastJsonDispatchTick = 0;
bool g_viewDirty = false;
bool g_statusDirty = false;
bool g_reevalPending = false;
uint64_t g_lastReevalTick = 0;
bool g_fastTargetMode = false;
bool g_diagEnabled = false;
bool IsDiagEnabled() { return g_diagEnabled; }

void MarkJsonDirty() {
    g_jsonDirty = true;
    ++g_jsonDirtyGen;
}
uint64_t g_lastMoveTick = 0;
double g_radarZoom = 0.28;
uint16_t g_hoverSid = 0;
uint16_t g_selSellSid = 0;
uint16_t g_selBuySid = 0;
bool g_hasMyPos = false;
uint16_t g_myX = 0;
uint16_t g_myZ = 0;
uint16_t g_myY = 36;
uint16_t g_mySid = 0;
uint16_t g_mySidCandidate = 0;
double g_estX = 0.0;
double g_estZ = 0.0;
bool g_hasEstPos = false;
uint64_t g_estPosTick = 0;
double g_walkEstSpeed = 90.0;
bool g_walkLast06Moving = false;
uint32_t g_maxScanDistSq = 360u * 360u; // ~36.0 oyun birimi (sunucu pazar acma menzili)
ScanPhase g_scanPhase = ScanPhase::Idle;
uint16_t g_scanSid = 0;
uint8_t g_scanCloseOp = 0;
uint8_t g_scanServerOpenOp = 0;
bool g_scanCloseRetrySent = false;
uint8_t g_userServerOpenOp = 0;
uint16_t g_userServerOpenSid = 0;
bool g_multiInstanceDetected = false;
enum class PendingUserOpenStage {
    None = 0,
    WaitCloseOrStopSettle,
    WaitTargetSettle
};
PendingUserOpenStage g_pendingUserOpenStage = PendingUserOpenStage::None;
bool g_pendingUserOpenWaitClose = false;
uint8_t g_pendingUserOpenCloseOp = 0;
bool g_pendingUserOpenCloseRetrySent = false;
uint8_t g_userOpenRetryCount = 0;
bool g_userOpenTriedAlt = false;
bool g_userOpenPostStopPending = false;
uint64_t g_userOpenSentTick = 0;
bool g_userOpenInFlightBuy = false;
uint16_t g_pendingUserOpenSid = 0;
bool g_pendingUserOpenBuy = false;
uint64_t g_pendingUserOpenTick = 0;
uint64_t g_pendingUserOpenStartTick = 0;
uint64_t g_scanStepTick = 0;
uint64_t g_lastRetrySweepTick = 0;
int g_consecTimeouts = 0;
uint64_t g_scanBackoffUntilTick = 0;
uint64_t g_nextScanReadyTick = 0;
uint32_t g_scanSettleDelayMs = 120;
uint32_t g_scanCloseDelayMs = 150;
uint64_t g_tourSnapBackoffUntilTick = 0;

uint32_t NextJitterMs(uint32_t minMs, uint32_t maxMs) {
    if (maxMs <= minMs) return minMs;
    thread_local uint64_t rng = 0;
    if (rng == 0) {
        rng = GetTickCount64()
            ^ (static_cast<uint64_t>(GetCurrentProcessId()) << 16)
            ^ (static_cast<uint64_t>(GetCurrentThreadId()) << 32)
            ^ 0x9E3779B97F4A7C15ULL;
        if (rng == 0) rng = 1;
    }
    rng ^= rng >> 12;
    rng ^= rng << 25;
    rng ^= rng >> 27;
    uint64_t val = rng * 0x2545F4914F6CDD1DULL;
    return minMs + static_cast<uint32_t>(val % (static_cast<uint64_t>(maxMs - minMs) + 1ULL));
}
int g_sortCol = 8; // Default sort by Price
bool g_sortAsc = true;
int g_arbSortCol = 6; // Default sort by Profit desc
bool g_arbSortAsc = false;
int g_misSortCol = 3; // Default sort by Diff desc
bool g_misSortAsc = false;
wchar_t g_exeDir[MAX_PATH]{};
wchar_t g_jsonPath[MAX_PATH]{};
wchar_t g_historyPath[MAX_PATH]{};
wchar_t g_diagPath[MAX_PATH]{};
wchar_t g_watchPath[MAX_PATH]{};
wchar_t g_misIgnorePath[MAX_PATH]{};
wchar_t g_pipeName[128] = L"\\\\.\\pipe\\Ko4FunPazarTap";

uint16_t ReadU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

std::string NowTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32]{};
    snprintf(buf, sizeof(buf), "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::string FormatCommas(uint64_t val) {
    char raw[32]{};
    snprintf(raw, sizeof(raw), "%llu", static_cast<unsigned long long>(val));
    std::string s(raw);
    std::string out;
    int cnt = 0;
    for (int i = static_cast<int>(s.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && (cnt % 3) == 0) out.push_back(',');
        out.push_back(s[i]);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring w(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), len);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string s(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), len, nullptr, nullptr);
    return s;
}

std::vector<uint8_t> ParseHexBytes(const std::string& hexStr) {
    std::vector<uint8_t> out;
    out.reserve(hexStr.size() / 3 + 1);
    size_t i = 0;
    while (i < hexStr.size()) {
        while (i < hexStr.size() && hexStr[i] == ' ') ++i;
        if (i + 1 >= hexStr.size()) break;
        auto hv = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return -1;
        };
        int hi = hv(hexStr[i]);
        int lo = hv(hexStr[i + 1]);
        if (hi < 0 || lo < 0) break;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
        i += 2;
    }
    return out;
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c < 0x20) continue;
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

void LoadItemNamesFile(const wchar_t* path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD size = GetFileSize(h, nullptr);
    if (size > 0 && size < 16 * 1024 * 1024) {
        std::string buf(size, '\0');
        DWORD read = 0;
        if (ReadFile(h, buf.data(), size, &read, nullptr) && read > 0) {
            size_t pos = 0;
            if (read >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF &&
                static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) {
                pos = 3;
            }
            while (pos < read) {
                size_t nl = buf.find('\n', pos);
                if (nl == std::string::npos) nl = read;
                std::string line = buf.substr(pos, nl - pos);
                pos = nl + 1;
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
                    line.pop_back();
                }
                if (line.empty() || line[0] == '#' || line[0] == ';') continue;
                size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                uint32_t id = strtoul(line.substr(0, eq).c_str(), nullptr, 10);
                std::string val = line.substr(eq + 1);
                size_t first = val.find_first_not_of(" \t");
                if (first != std::string::npos) val = val.substr(first);
                if (id != 0 && !val.empty()) {
                    g_itemNames[id] = val;
                    std::string base = val;
                    size_t pPos = base.rfind("(+");
                    if (pPos != std::string::npos && pPos > 0) {
                        while (pPos > 0 && base[pPos - 1] == ' ') --pPos;
                        base.resize(pPos);
                    }
                    if (!base.empty()) {
                        if (g_baseItemNames100.find(id / 100) == g_baseItemNames100.end()) {
                            g_baseItemNames100[id / 100] = base;
                        }
                        if (g_baseItemNames1000.find(id / 1000) == g_baseItemNames1000.end()) {
                            g_baseItemNames1000[id / 1000] = base;
                        }
                        if (((id / 10000) % 10) == 1 && (id / 1000) >= 10) {
                            uint32_t normKey = (id / 1000) - 10;
                            if (g_baseItemNames1000.find(normKey) == g_baseItemNames1000.end()) {
                                g_baseItemNames1000[normKey] = base;
                            }
                        }
                    }
                }
            }
        }
    }
    CloseHandle(h);
}

std::string ResolveItemName(uint32_t itemId) {
    if (itemId == 0) return "";
    auto it = g_itemNames.find(itemId);
    if (it != g_itemNames.end() && !it->second.empty()) return it->second;
    auto b100 = g_baseItemNames100.find(itemId / 100);
    if (b100 != g_baseItemNames100.end() && !b100->second.empty()) {
        uint32_t rem = itemId % 100;
        return b100->second + (rem > 0 ? ("(+" + std::to_string(rem) + "?)") : "");
    }
    auto b1000 = g_baseItemNames1000.find(itemId / 1000);
    if (b1000 != g_baseItemNames1000.end() && !b1000->second.empty()) {
        return b1000->second + " [#" + std::to_string(itemId % 1000) + "]";
    }
    if (((itemId / 10000) % 10) == 1 && (itemId / 1000) >= 10) {
        auto reb10 = g_baseItemNames1000.find((itemId / 1000) - 10);
        if (reb10 != g_baseItemNames1000.end() && !reb10->second.empty()) {
            return reb10->second + " (Reb #" + std::to_string(itemId % 1000) + ")";
        }
    }
    if ((itemId / 1000) > 1) {
        auto reb1 = g_baseItemNames1000.find((itemId / 1000) - 1);
        if (reb1 != g_baseItemNames1000.end() && !reb1->second.empty()) {
            return reb1->second + " (Reb #" + std::to_string(itemId % 1000) + ")";
        }
    }
    return "Item#" + std::to_string(itemId);
}

std::string BuildPazarJsonString() {
    std::string json;
    json.reserve(g_merchants.size() * 640 + 64);
    json = "{\n  \"merchants\": [\n";
    bool firstM = true;
    for (const auto& [sid, m] : g_merchants) {
        if (!m.active || !m.scanned) continue;
        if (!firstM) json += ",\n";
        firstM = false;

        char mHdr[256]{};
        snprintf(mHdr, sizeof(mHdr),
            "    {\n      \"seller_id\": \"0x%04X\",\n      \"status\": \"%s\",\n      \"updated_at\": \"%s\",\n      \"slots\": [",
            sid, JsonEscape(m.status).c_str(), JsonEscape(m.updatedAt).c_str());
        json += mHdr;

        bool firstS = true;
        for (size_t i = 0; i < m.slots.size(); ++i) {
            const auto& sl = m.slots[i];
            if (sl.itemId == 0 || sl.count == 0) continue;
            if (!firstS) json += ",";
            firstS = false;
            std::string escName = JsonEscape(ResolveItemName(sl.itemId));
            char sBuf[192]{};
            snprintf(sBuf, sizeof(sBuf), "\n        {\"slot\": %zu, \"item_id\": %u, \"name\": \"", i, sl.itemId);
            json += sBuf;
            json += escName;
            snprintf(sBuf, sizeof(sBuf), "\", \"count\": %u, \"durability\": %u, \"price\": %u}",
                sl.count, sl.durability, sl.price);
            json += sBuf;
        }
        json += firstS ? "]\n    }" : "\n      ]\n    }";
    }
    json += "\n  ]\n}\n";
    return json;
}

bool WritePazarJsonFileAtomic(const std::string& json) {
    if (!g_jsonPath[0]) return false;
    AcquireSRWLockExclusive(&g_jsonFileLock);
    bool savedOk = false;
    std::wstring tmpPath = std::wstring(g_jsonPath) + L".tmp";
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        size_t totalWritten = 0;
        BOOL wOk = TRUE;
        while (totalWritten < json.size()) {
            DWORD chunk = static_cast<DWORD>(std::min<size_t>(json.size() - totalWritten, 1u << 20));
            DWORD w = 0;
            if (!WriteFile(h, json.data() + totalWritten, chunk, &w, nullptr) || w == 0) {
                wOk = FALSE;
                break;
            }
            totalWritten += w;
        }
        if (wOk && totalWritten == json.size()) FlushFileBuffers(h);
        CloseHandle(h);
        if (wOk && totalWritten == json.size() && MoveFileExW(tmpPath.c_str(), g_jsonPath, MOVEFILE_REPLACE_EXISTING)) {
            savedOk = true;
        } else {
            DeleteFileW(tmpPath.c_str());
        }
    }
    ReleaseSRWLockExclusive(&g_jsonFileLock);
    return savedOk;
}

bool SavePazarJsonAtomic() {
    std::string json = BuildPazarJsonString();
    AcquireSRWLockExclusive(&g_ioLock);
    g_ioHasJsonJob = false;
    g_ioPendingJson.clear();
    ReleaseSRWLockExclusive(&g_ioLock);
    ++g_jsonDirtyGen;
    g_jsonInFlightGen = 0;
    bool savedOk = WritePazarJsonFileAtomic(json);
    if (savedOk) g_jsonDirty = false;
    return savedOk;
}

void AppendHistoryFileChunk(const std::string& chunk) {
    if (chunk.empty() || !g_historyPath[0]) return;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(g_historyPath, GetFileExInfoStandard, &fad)) {
        uint64_t curSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (curSize >= kHistoryLogMaxBytes) {
            std::wstring rotPath = std::wstring(g_historyPath) + L".1";
            MoveFileExW(g_historyPath, rotPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    HANDLE h = CreateFileW(g_historyPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(h, chunk.data(), static_cast<DWORD>(chunk.size()), &w, nullptr);
        CloseHandle(h);
    }
}

void AppendDiagFileChunk(const std::string& chunk) {
    if (chunk.empty() || !g_diagPath[0]) return;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(g_diagPath, GetFileExInfoStandard, &fad)) {
        uint64_t curSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (curSize >= kDiagLogMaxBytes) {
            std::wstring rotPath = std::wstring(g_diagPath) + L".1";
            MoveFileExW(g_diagPath, rotPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    HANDLE h = CreateFileW(g_diagPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(h, chunk.data(), static_cast<DWORD>(chunk.size()), &w, nullptr);
        CloseHandle(h);
    }
}

void EnqueuePazarJsonSaveAsync() {
    std::string json = BuildPazarJsonString();
    uint64_t gen = g_jsonDirtyGen;
    if (!g_ioThread || !g_ioWakeEvent) {
        if (WritePazarJsonFileAtomic(json)) g_jsonDirty = false;
        return;
    }
    g_jsonInFlightGen = gen;
    AcquireSRWLockExclusive(&g_ioLock);
    g_ioPendingJson = std::move(json);
    g_ioPendingJsonGen = gen;
    g_ioHasJsonJob = true;
    ReleaseSRWLockExclusive(&g_ioLock);
    SetEvent(g_ioWakeEvent);
}

void EnqueueHistoryAppendAsync(std::string&& chunk) {
    if (chunk.empty() || !g_historyPath[0]) return;
    if (!g_ioThread || !g_ioWakeEvent) {
        AppendHistoryFileChunk(chunk);
        return;
    }
    AcquireSRWLockExclusive(&g_ioLock);
    g_ioPendingHistory += chunk;
    ReleaseSRWLockExclusive(&g_ioLock);
    SetEvent(g_ioWakeEvent);
}

DWORD WINAPI DiskIoWorkerThread(LPVOID) {
    if (!g_ioWakeEvent) return 0;
    for (;;) {
        bool hasJson = false;
        uint64_t jsonGen = 0;
        std::string jsonCopy;
        std::string histCopy;
        std::string diagCopy;

        AcquireSRWLockExclusive(&g_ioLock);
        if (g_ioHasJsonJob) {
            hasJson = true;
            jsonGen = g_ioPendingJsonGen;
            jsonCopy.swap(g_ioPendingJson);
            g_ioHasJsonJob = false;
        }
        if (!g_ioPendingHistory.empty()) {
            histCopy.swap(g_ioPendingHistory);
        }
        if (!g_ioPendingDiag.empty()) {
            diagCopy.swap(g_ioPendingDiag);
        }
        bool stopping = g_ioStop.load(std::memory_order_acquire);
        ReleaseSRWLockExclusive(&g_ioLock);

        if (!histCopy.empty()) {
            AppendHistoryFileChunk(histCopy);
        }
        if (!diagCopy.empty()) {
            AppendDiagFileChunk(diagCopy);
        }
        if (hasJson) {
            bool ok = WritePazarJsonFileAtomic(jsonCopy);
            if (HWND targetHwnd = g_pipeTargetHwnd.load(std::memory_order_acquire)) {
                PostMessageW(targetHwnd, WM_JSON_SAVED, ok ? 1 : 0, static_cast<LPARAM>(jsonGen));
            }
        }
        if (stopping && !hasJson && histCopy.empty() && diagCopy.empty()) {
            break;
        }
        if (!hasJson && histCopy.empty() && diagCopy.empty()) {
            WaitForSingleObject(g_ioWakeEvent, INFINITE);
        }
    }
    return 0;
}

std::vector<uint8_t> LzfDecompress(const uint8_t* in, size_t inLen, size_t outCap) {
    constexpr size_t kMaxOut = 256 * 1024;
    std::vector<uint8_t> out;
    if (outCap > kMaxOut) return out;
    out.reserve(outCap);
    size_t ip = 0;
    while (ip < inLen) {
        uint8_t ctrl = in[ip++];
        if (ctrl < 32) {
            size_t len = static_cast<size_t>(ctrl) + 1;
            if (ip + len > inLen || out.size() + len > kMaxOut) return {};
            out.insert(out.end(), in + ip, in + ip + len);
            ip += len;
        } else {
            size_t len = ctrl >> 5;
            size_t refOffset = ((ctrl & 0x1F) << 8) + 1;
            if (len == 7) {
                if (ip >= inLen) return {};
                len += in[ip++];
            }
            if (ip >= inLen) return {};
            refOffset += in[ip++];
            len += 2;
            if (refOffset > out.size() || out.size() + len > kMaxOut) return {};
            size_t ref = out.size() - refOffset;
            for (size_t k = 0; k < len; ++k) {
                out.push_back(out[ref + k]);
            }
        }
    }
    return out;
}

bool ParseUserRecordPos(const uint8_t* rec, size_t maxLen, uint16_t& sid, uint16_t& x, uint16_t& z, size_t& advance, std::string* outName = nullptr) {
    advance = 0;
    if (outName) outName->clear();
    if (!rec || maxLen < 32) return false;
    sid = ReadU16(rec + 1);
    const size_t nlen = static_cast<size_t>(rec[3]);
    if (nlen > maxLen - 4) return false;
    const size_t p = 4 + nlen;
    if (maxLen - p < 28) return false;
    const size_t clen = static_cast<size_t>(rec[p + 8]);
    if (clen > maxLen - p - 28) return false;
    const size_t posOff = p + 24 + clen;
    if (posOff > maxLen || maxLen - posOff < 4) return false;
    if (outName && nlen > 0) {
        outName->assign(reinterpret_cast<const char*>(rec + 4), nlen);
    }
    x = ReadU16(rec + posOff);
    z = ReadU16(rec + posOff + 2);
    advance = 188 + nlen + clen;
    return true;
}

void SyncEstPosToMyPos(uint64_t now) {
    g_estX = static_cast<double>(g_myX);
    g_estZ = static_cast<double>(g_myZ);
    g_hasEstPos = g_hasMyPos;
    g_estPosTick = now;
}

void AdvanceEstPos(uint64_t now) {
    if (!g_hasMyPos) return;
    if (!g_hasEstPos) {
        SyncEstPosToMyPos(now);
        return;
    }
    if (g_walking && g_keyWDown && g_walkHeadingValid && g_walkLast06Moving && !g_walkStuckFrozen) {
        if (g_lastPosPacketTick != 0 && (now - g_lastPosPacketTick <= 1350ULL)) {
            double dtSec = (now > g_estPosTick) ? std::min(0.25, static_cast<double>(now - g_estPosTick) / 1000.0) : 0.0;
            if (dtSec > 0.0) {
                g_estX += sin(g_walkHeadingAngle) * g_walkEstSpeed * dtSec;
                g_estZ += cos(g_walkHeadingAngle) * g_walkEstSpeed * dtSec;
            }
        }
        double driftX = g_estX - static_cast<double>(g_myX);
        double driftZ = g_estZ - static_cast<double>(g_myZ);
        double drift = hypot(driftX, driftZ);
        if (drift > kMaxEstPosDriftRaw) {
            double s = kMaxEstPosDriftRaw / drift;
            g_estX = static_cast<double>(g_myX) + driftX * s;
            g_estZ = static_cast<double>(g_myZ) + driftZ * s;
        }
    } else {
        g_estX = static_cast<double>(g_myX);
        g_estZ = static_cast<double>(g_myZ);
    }
    g_estPosTick = now;
}

double EffectiveMyX() {
    return (g_walking && g_keyWDown && g_walkHeadingValid && g_hasEstPos) ? g_estX : static_cast<double>(g_myX);
}

double EffectiveMyZ() {
    return (g_walking && g_keyWDown && g_walkHeadingValid && g_hasEstPos) ? g_estZ : static_cast<double>(g_myZ);
}

uint32_t SellerDistSq(const MerchantRecord& m) {
    if (!g_hasMyPos || !m.hasPos) return UINT32_MAX;
    int64_t dx = static_cast<int64_t>(m.posX) - static_cast<int64_t>(g_myX);
    int64_t dz = static_cast<int64_t>(m.posZ) - static_cast<int64_t>(g_myZ);
    uint64_t d2 = static_cast<uint64_t>(dx * dx + dz * dz);
    return (d2 >= UINT32_MAX) ? UINT32_MAX : static_cast<uint32_t>(d2);
}

uint32_t SellerEstDistSq(const MerchantRecord& m) {
    if (!g_hasMyPos || !m.hasPos) return UINT32_MAX;
    double dx = static_cast<double>(m.posX) - EffectiveMyX();
    double dz = static_cast<double>(m.posZ) - EffectiveMyZ();
    double d2 = dx * dx + dz * dz;
    if (d2 >= static_cast<double>(UINT32_MAX)) return UINT32_MAX;
    return static_cast<uint32_t>(d2);
}

void EnqueueDiagLine(const char* line) {
    if (!line || !line[0] || !g_diagEnabled || !g_diagPath[0]) return;
    if (!g_ioThread || !g_ioWakeEvent) {
        AppendDiagFileChunk(line);
        return;
    }
    AcquireSRWLockExclusive(&g_ioLock);
    g_ioPendingDiag += line;
    ReleaseSRWLockExclusive(&g_ioLock);
    SetEvent(g_ioWakeEvent);
}

inline void LogDiagPassedNodeOnce(size_t pathIdx, double tVal, double lateralDist, uint64_t now) {
    if (!g_diagEnabled) return;
    if (pathIdx == g_lastDiagPassedNodeIdx &&
        now >= g_lastDiagPassedNodeTick &&
        (now - g_lastDiagPassedNodeTick) < 1000ULL) {
        return;
    }
    g_lastDiagPassedNodeIdx = pathIdx;
    g_lastDiagPassedNodeTick = now;
    char dline[192]{};
    snprintf(dline, sizeof(dline),
        "%llu LOOKAHEAD_PASSED_NODE idx=%zu t=%.3f lateral=%.1f\n",
        static_cast<unsigned long long>(now), pathIdx, tVal, lateralDist);
    EnqueueDiagLine(dline);
}

struct DiagEventThrottle {
    uint64_t lastRouteId = 0;
    size_t   lastIdx = static_cast<size_t>(-1);
    uint64_t lastTick = 0;
    bool Allow(uint64_t routeId, size_t idx, uint64_t now) {
        if (lastTick != 0 && lastRouteId == routeId && lastIdx == idx &&
            now >= lastTick && (now - lastTick) < 1000ULL) {
            return false;
        }
        lastRouteId = routeId;
        lastIdx = idx;
        lastTick = now;
        return true;
    }
};

static DiagEventThrottle g_diagThrottleStall{};
static DiagEventThrottle g_diagThrottleRecEnter{};
static DiagEventThrottle g_diagThrottleRecStep{};
static DiagEventThrottle g_diagThrottleRecExit{};
static DiagEventThrottle g_diagThrottleStuckPt{};
static DiagEventThrottle g_diagThrottleReplan{};

static bool     g_diagRecActive = false;
static uint16_t g_diagRecEnterX = 0;
static uint16_t g_diagRecEnterZ = 0;
static uint64_t g_diagRecEnterTick = 0;
static int      g_diagRecSubPhase = 0;
static int      g_diagRecStage = 0;
static char     g_diagRecKey = '-';

static uint64_t g_diagWallTrackRouteId = 0;
static size_t   g_diagWallTrackIdx = static_cast<size_t>(-1);
static uint64_t g_diagWallTrackSinceTick = 0;
static uint16_t g_diagWallTrackRefX = 0;
static uint16_t g_diagWallTrackRefZ = 0;
static uint64_t g_diagWallLoggedRouteId = 0;
static size_t   g_diagWallLoggedIdx = static_cast<size_t>(-1);

void LogDiagStuckPointRecord(uint64_t now, int gridRow, int gridCol, size_t activeCount, size_t maxCount, bool isFull, bool rejected, const char* reason) {
    if (!g_diagEnabled) return;
    if (!g_diagThrottleStuckPt.Allow(g_walkRouteId, g_walkPathIdx, now)) return;
    char dline[256]{};
    snprintf(dline, sizeof(dline),
        "%llu STUCK_POINT_RECORD routeId=%llu idx=%zu grid=(%d,%d) active=%zu max=%zu full=%d rejected=%d reason=%s\n",
        static_cast<unsigned long long>(now),
        static_cast<unsigned long long>(g_walkRouteId),
        g_walkPathIdx, gridRow, gridCol, activeCount, maxCount,
        isFull ? 1 : 0, rejected ? 1 : 0, reason ? reason : "UNKNOWN");
    EnqueueDiagLine(dline);
}

void LogDiagReplan(uint64_t now, const char* reason, uint64_t oldRouteId, uint64_t newRouteId, size_t nodeCount, bool fromCache) {
    if (!g_diagEnabled) return;
    if (!g_diagThrottleReplan.Allow(newRouteId, g_walkPathIdx, now)) return;
    char dline[256]{};
    snprintf(dline, sizeof(dline),
        "%llu REPLAN reason=%s oldRouteId=%llu newRouteId=%llu nodes=%zu fromCache=%d\n",
        static_cast<unsigned long long>(now),
        reason ? reason : "UNKNOWN",
        static_cast<unsigned long long>(oldRouteId),
        static_cast<unsigned long long>(newRouteId),
        nodeCount, fromCache ? 1 : 0);
    EnqueueDiagLine(dline);
}

inline void LogDiagStallDetect(uint64_t now, uint64_t routeId, size_t idx, uint16_t myX, uint16_t myZ,
                               uint16_t nodeX, uint16_t nodeZ, double nodeDist, uint64_t last06Tick, uint64_t sinceProgMs) {
    if (!g_diagEnabled) return;
    if (!g_diagThrottleStall.Allow(routeId, idx, now)) return;
    const long long age06Ms = (last06Tick > 0 && now >= last06Tick)
        ? static_cast<long long>(now - last06Tick) : -1LL;
    char dline[288]{};
    snprintf(dline, sizeof(dline),
        "%llu STALL_DETECT routeId=%llu idx=%zu my=(%u,%u) node=(%u,%u) dist=%.1f last06AgeMs=%lld sinceProgMs=%llu\n",
        static_cast<unsigned long long>(now),
        static_cast<unsigned long long>(routeId), idx,
        static_cast<unsigned int>(myX), static_cast<unsigned int>(myZ),
        static_cast<unsigned int>(nodeX), static_cast<unsigned int>(nodeZ),
        nodeDist, age06Ms, static_cast<unsigned long long>(sinceProgMs));
    EnqueueDiagLine(dline);
}

inline void LogDiagRecoveryEnter(uint64_t now, uint64_t routeId, size_t idx, int stage, int subPhase, char keyCh, uint64_t durMs, uint16_t myX, uint16_t myZ) {
    if (!g_diagEnabled) return;
    g_diagRecActive = true;
    g_diagRecEnterX = myX;
    g_diagRecEnterZ = myZ;
    g_diagRecEnterTick = now;
    g_diagRecSubPhase = subPhase;
    g_diagRecStage = stage;
    g_diagRecKey = keyCh;
    if (!g_diagThrottleRecEnter.Allow(routeId, idx, now)) return;
    char dline[256]{};
    snprintf(dline, sizeof(dline),
        "%llu RECOVERY_ENTER routeId=%llu idx=%zu stage=%d subPhase=%d key=%c durMs=%llu enter=(%u,%u)\n",
        static_cast<unsigned long long>(now),
        static_cast<unsigned long long>(routeId), idx,
        stage, subPhase, keyCh, static_cast<unsigned long long>(durMs),
        static_cast<unsigned int>(myX), static_cast<unsigned int>(myZ));
    EnqueueDiagLine(dline);
}

inline void LogDiagRecoveryStep(uint64_t now, uint64_t routeId, size_t idx, int stage, int prevSub, int nextSub, char keyCh, uint64_t durMs, uint16_t myX, uint16_t myZ) {
    if (!g_diagEnabled) return;
    g_diagRecSubPhase = nextSub;
    g_diagRecStage = stage;
    g_diagRecKey = keyCh;
    if (!g_diagThrottleRecStep.Allow(routeId, idx, now)) return;
    char dline[288]{};
    snprintf(dline, sizeof(dline),
        "%llu RECOVERY_STEP routeId=%llu idx=%zu stage=%d prevSub=%d subPhase=%d key=%c durMs=%llu enter=(%u,%u) pos=(%u,%u)\n",
        static_cast<unsigned long long>(now),
        static_cast<unsigned long long>(routeId), idx,
        stage, prevSub, nextSub, keyCh, static_cast<unsigned long long>(durMs),
        static_cast<unsigned int>(g_diagRecEnterX), static_cast<unsigned int>(g_diagRecEnterZ),
        static_cast<unsigned int>(myX), static_cast<unsigned int>(myZ));
    EnqueueDiagLine(dline);
}

inline void LogDiagRecoveryExit(uint64_t now, uint64_t routeId, size_t idx, int subPhase, const char* reason, uint16_t myX, uint16_t myZ) {
    if (!g_diagEnabled) return;
    const int useSub = (subPhase != 0) ? subPhase : g_diagRecSubPhase;
    const uint64_t durMs = (g_diagRecEnterTick > 0 && now >= g_diagRecEnterTick) ? (now - g_diagRecEnterTick) : 0ULL;
    const double moved = std::hypot(static_cast<double>(myX) - static_cast<double>(g_diagRecEnterX),
                                    static_cast<double>(myZ) - static_cast<double>(g_diagRecEnterZ));
    const char keyCh = g_diagRecKey;
    const int stage = g_diagRecStage;
    const uint16_t enterX = g_diagRecEnterX;
    const uint16_t enterZ = g_diagRecEnterZ;
    g_diagRecActive = false;
    if (!g_diagThrottleRecExit.Allow(routeId, idx, now)) return;
    char dline[320]{};
    snprintf(dline, sizeof(dline),
        "%llu RECOVERY_EXIT routeId=%llu idx=%zu stage=%d subPhase=%d key=%c durMs=%llu enter=(%u,%u) exit=(%u,%u) moved=%.1f reason=%s\n",
        static_cast<unsigned long long>(now),
        static_cast<unsigned long long>(routeId), idx,
        stage, useSub, keyCh, static_cast<unsigned long long>(durMs),
        static_cast<unsigned int>(enterX), static_cast<unsigned int>(enterZ),
        static_cast<unsigned int>(myX), static_cast<unsigned int>(myZ),
        moved, reason ? reason : "replan");
    EnqueueDiagLine(dline);
}

inline void ResetDiagWallNearTracker() {
    g_diagWallTrackSinceTick = 0;
}

inline void UpdateDiagWallNear(uint64_t now) {
    if (!g_diagEnabled) return;
    if (g_diagWallTrackSinceTick == 0 ||
        g_diagWallTrackRouteId != g_walkRouteId ||
        g_diagWallTrackIdx != g_walkPathIdx) {
        g_diagWallTrackRouteId = g_walkRouteId;
        g_diagWallTrackIdx = g_walkPathIdx;
        g_diagWallTrackSinceTick = now;
        g_diagWallTrackRefX = g_myX;
        g_diagWallTrackRefZ = g_myZ;
        return;
    }
    const double moved06 = std::hypot(static_cast<double>(g_myX) - static_cast<double>(g_diagWallTrackRefX),
                                      static_cast<double>(g_myZ) - static_cast<double>(g_diagWallTrackRefZ));
    if (moved06 >= 15.0) {
        g_diagWallTrackSinceTick = now;
        g_diagWallTrackRefX = g_myX;
        g_diagWallTrackRefZ = g_myZ;
        return;
    }
    if (now >= g_diagWallTrackSinceTick && (now - g_diagWallTrackSinceTick) >= 1500ULL) {
        if (g_diagWallLoggedRouteId == g_walkRouteId && g_diagWallLoggedIdx == g_walkPathIdx) return;
        g_diagWallLoggedRouteId = g_walkRouteId;
        g_diagWallLoggedIdx = g_walkPathIdx;
        const double wallGrid = g_navMap.EstimateWallDistGrid(g_myX, g_myZ);
        char dline[288]{};
        snprintf(dline, sizeof(dline),
            "%llu WALL_NEAR routeId=%llu idx=%zu my=(%u,%u) head=%.3f node=(%u,%u) moved=%.1f durMs=%llu wallGrid=%.1f\n",
            static_cast<unsigned long long>(now),
            static_cast<unsigned long long>(g_walkRouteId), g_walkPathIdx,
            static_cast<unsigned int>(g_myX), static_cast<unsigned int>(g_myZ),
            g_walkHeadingAngle,
            static_cast<unsigned int>(g_walkTargetX), static_cast<unsigned int>(g_walkTargetZ),
            moved06, static_cast<unsigned long long>(now - g_diagWallTrackSinceTick), wallGrid);
        EnqueueDiagLine(dline);
    }
}

inline bool AdvanceIntermediateWaypoints(double effX, double effZ, uint64_t now) {
    bool advanced = false;
    while (g_walkPathIdx + 1 < g_walkPath.size()) {
        const Waypoint& subWp = g_walkPath[g_walkPathIdx];
        const Waypoint& nxtSub = g_walkPath[g_walkPathIdx + 1];
        const double nodeEst = std::hypot(static_cast<double>(subWp.x) - effX,
                                          static_cast<double>(subWp.z) - effZ);
        const double nodeReal = std::hypot(static_cast<double>(subWp.x) - static_cast<double>(g_myX),
                                           static_cast<double>(subWp.z) - static_cast<double>(g_myZ));
        const bool withinIntermediateR = (std::min(nodeEst, nodeReal) <= 34.0);
        const PassedNodeEval passEv = EvaluatePassedNode(subWp, nxtSub, effX, effZ);
        bool crossedSeg = false;
        if (!withinIntermediateR && !passEv.passed && !advanced &&
            g_walkHasPrevReal06 &&
            g_walkPrevReal06RouteId == g_walkRouteId &&
            g_walkPrevReal06PathIdx == g_walkPathIdx &&
            passEv.segLen > 1.0 &&
            passEv.t > 0.0 &&
            passEv.lateralDist <= walkcfg::kPassedNodeMaxLateralRaw) {
            const PassedNodeEval realPassEv = EvaluatePassedNode(
                subWp, nxtSub, static_cast<double>(g_myX), static_cast<double>(g_myZ));
            const double realOvershoot = (realPassEv.t > 1.0) ? ((realPassEv.t - 1.0) * realPassEv.segLen) : 0.0;
            const double estOvershoot = (passEv.t > 1.0) ? ((passEv.t - 1.0) * passEv.segLen) : 0.0;
            const double stepX = static_cast<double>(g_myX) - static_cast<double>(g_walkPrevReal06X);
            const double stepZ = static_cast<double>(g_myZ) - static_cast<double>(g_walkPrevReal06Z);
            const double segX = static_cast<double>(nxtSub.x) - static_cast<double>(subWp.x);
            const double segZ = static_cast<double>(nxtSub.z) - static_cast<double>(subWp.z);
            const double stepForwardDot = stepX * segX + stepZ * segZ;
            if (realPassEv.t > 0.0 &&
                realPassEv.lateralDist <= walkcfg::kPassedNodeMaxLateralRaw &&
                realOvershoot <= 160.0 &&
                estOvershoot <= 160.0 &&
                stepForwardDot > 0.0) {
                const double d2Cross = ClosestDistSqPointToSeg(
                    static_cast<double>(g_walkPrevReal06X), static_cast<double>(g_walkPrevReal06Z),
                    static_cast<double>(g_myX), static_cast<double>(g_myZ),
                    static_cast<double>(subWp.x), static_cast<double>(subWp.z));
                crossedSeg = (d2Cross <= 34.0 * 34.0);
            }
        }
        if (withinIntermediateR || crossedSeg || passEv.passed) {
            if (passEv.passed) {
                LogDiagPassedNodeOnce(g_walkPathIdx, passEv.t, passEv.lateralDist, now);
            }
            const size_t oldIdx = g_walkPathIdx;
            const double advDist = std::min(nodeEst, nodeReal);
            ++g_walkPathIdx;
            g_walkHasPrevReal06 = false;
            g_walkPrevReal06RouteId = 0;
            g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
            if (g_diagEnabled) {
                const char* reason = withinIntermediateR ? "ARRIVE" : (passEv.passed ? "PASSED" : "CROSSED");
                char dline[224]{};
                if (passEv.segLen > 1.0) {
                    snprintf(dline, sizeof(dline),
                        "%llu WAYPOINT_ADVANCE oldIdx=%zu newIdx=%zu reason=%s dist=%.1f t=%.3f lateral=%.1f\n",
                        static_cast<unsigned long long>(now), oldIdx, g_walkPathIdx,
                        reason, advDist, passEv.t, passEv.lateralDist);
                } else {
                    snprintf(dline, sizeof(dline),
                        "%llu WAYPOINT_ADVANCE oldIdx=%zu newIdx=%zu reason=%s dist=%.1f\n",
                        static_cast<unsigned long long>(now), oldIdx, g_walkPathIdx,
                        reason, advDist);
                }
                EnqueueDiagLine(dline);
            }
            g_walkTargetX = g_walkPath[g_walkPathIdx].x;
            g_walkTargetZ = g_walkPath[g_walkPathIdx].z;
            g_walkBestDist = std::hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                        static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
            g_walkLastProgressTick = now;
            g_walkTurnsSinceProgress = 0;
            g_walkPrevErr = 0.0;
            advanced = true;
        } else {
            break;
        }
    }
    return advanced;
}

void LogScanDiagReply(uint16_t sid, uint8_t subOp, uint8_t resultCode, const MerchantRecord* rec,
                      bool sideFromHintSnap, bool triedAltSnap) {
    if (!g_diagEnabled || !g_diagPath[0]) return;
    int distRaw = -1;
    int estDistRaw = -1;
    if (rec && g_hasMyPos && rec->hasPos) {
        distRaw = static_cast<int>(llround(sqrt(static_cast<double>(SellerDistSq(*rec)))));
        estDistRaw = static_cast<int>(llround(sqrt(static_cast<double>(SellerEstDistSq(*rec)))));
    }
    char line[160]{};
    snprintf(line, sizeof(line), "%llu 0x%04X 68%02X %02X %d %d %d %d %d\n",
        static_cast<unsigned long long>(GetTickCount64()),
        sid, subOp, resultCode, distRaw, estDistRaw,
        g_walking ? 1 : 0, sideFromHintSnap ? 1 : 0, triedAltSnap ? 1 : 0);
    EnqueueDiagLine(line);
}

inline bool IsActivelyMovingForScan(uint64_t now) {
    if (now < g_walkStopSettleUntilTick) return true;
    const bool manualMovingPause = (g_tourPhase == TourPhase::Off &&
        ((g_lastMoveTick != 0 && now >= g_lastMoveTick && (now - g_lastMoveTick < 600ULL)) ||
         (g_walkLast06Moving && g_lastPosPacketTick != 0 && now >= g_lastPosPacketTick && (now - g_lastPosPacketTick < 1800ULL))));
    const bool autoMovingPause = (g_walking &&
        (g_keyWDown ||
         (g_walkLast06Moving && g_lastPosPacketTick != 0 && now >= g_lastPosPacketTick && (now - g_lastPosPacketTick < 1800ULL))));
    return manualMovingPause || autoMovingPause;
}

bool HasMovedSinceFail(const MerchantRecord& m) {
    if (!g_hasMyPos || !m.hasFailPos) return true;
    int64_t fdx = static_cast<int64_t>(g_myX) - static_cast<int64_t>(m.failX);
    int64_t fdz = static_cast<int64_t>(g_myZ) - static_cast<int64_t>(m.failZ);
    uint64_t d2 = static_cast<uint64_t>(fdx * fdx + fdz * fdz);
    return d2 >= static_cast<uint64_t>(kFailRetryMoveSq);
}

bool ShouldQueueMerchant(const MerchantRecord& m) {
    if (!m.active || m.scanned) return false;
    uint64_t now = GetTickCount64();
    if (m.busySkip || m.busyCount >= 3 ||
        (m.busyStreak >= 3 && m.lastBusyTick != 0 && (now - m.lastBusyTick < 180000ULL))) {
        uint64_t busyBaseTick = (m.lastBusyTick != 0) ? m.lastBusyTick : m.lastFailTick;
        if (now - busyBaseTick < 180000ULL) return false;
    } else if (m.busyTemp && (now - m.lastFailTick < 10000ULL)) {
        return false;
    }
    if (m.isBuying && !g_scanBuy) return false;
    uint32_t maxSq = (g_walking && g_keyWDown && g_walkHeadingValid) ? (335u * 335u) : g_maxScanDistSq;
    if (m.failCount >= 3) {
        const uint32_t shift = std::min<uint32_t>(m.failCount - 3u, 4u);
        const uint64_t backoffMs = std::min<uint64_t>(300000ULL, 20000ULL << shift);
        if (!m.hasPos || SellerEstDistSq(m) > maxSq || (now - m.lastFailTick < backoffMs)) return false;
        if (!HasMovedSinceFail(m) && (now - m.lastFailTick < 180000ULL)) return false;
    } else if (m.failed) {
        if (now - m.lastFailTick < 5000ULL) return false;
        if (!HasMovedSinceFail(m)) return false;
    }
    if (g_hasMyPos && (!m.hasPos || SellerEstDistSq(m) > maxSq)) return false;
    return true;
}

void QueueSellerScan(uint16_t sid) {
    if (!sid || g_inQueue.count(sid)) return;
    g_inQueue.insert(sid);
    g_scanQueue.push_back(sid);
}

void QueueSellerScanFront(uint16_t sid) {
    if (!sid) return;
    if (g_inQueue.count(sid)) {
        auto it = std::find(g_scanQueue.begin(), g_scanQueue.end(), sid);
        if (it != g_scanQueue.end()) g_scanQueue.erase(it);
        g_scanQueue.push_front(sid);
        return;
    }
    g_inQueue.insert(sid);
    g_scanQueue.push_front(sid);
}

bool SendPipeHex(const char* hexStr, bool highPriority = false) {
    if (!hexStr || !hexStr[0] || !g_pipeConnected.load()) return false;
    bool isCloseCmd = (strcmp(hexStr, "68 08") == 0 || strcmp(hexStr, "68 27") == 0);
    bool prio = highPriority || isCloseCmd;
    std::string line = "HEX ";
    line += hexStr;
    line += "\n";
    bool queued = false;
    AcquireSRWLockExclusive(&g_pipeSendLock);
    if (g_pipeSendQueue.size() < 256) {
        g_pipeSendQueue.push_back(std::move(line));
        queued = true;
    } else if (prio) {
        // Evict oldest non-close command so critical close packets (68 08 / 68 27) are never silently dropped
        auto evictIt = g_pipeSendQueue.end();
        for (auto it = g_pipeSendQueue.begin(); it != g_pipeSendQueue.end(); ++it) {
            if (*it != "HEX 68 08\n" && *it != "HEX 68 27\n") {
                evictIt = it;
                break;
            }
        }
        if (evictIt != g_pipeSendQueue.end()) {
            g_pipeSendQueue.erase(evictIt);
            g_pipeSendQueue.push_back(std::move(line));
            queued = true;
        } else if (isCloseCmd && !g_pipeSendQueue.empty()) {
            bool alreadyQueued = (std::find(g_pipeSendQueue.begin(), g_pipeSendQueue.end(), line) != g_pipeSendQueue.end());
            if (alreadyQueued) {
                queued = true;
            } else {
                g_pipeSendQueue.pop_front();
                g_pipeSendQueue.push_back(std::move(line));
                queued = true;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_pipeSendLock);
    if (queued && g_pipeSendEvent) SetEvent(g_pipeSendEvent);
    return queued;
}

uint16_t PopNearestFromQueue() {
    if (g_scanQueue.empty()) return 0;
    size_t bestIdx = 0;
    bool bestUnchanged = true;
    uint32_t bestDist = UINT32_MAX;
    for (size_t i = 0; i < g_scanQueue.size(); ++i) {
        auto it = g_merchants.find(g_scanQueue[i]);
        bool unchanged = (it != g_merchants.end()) ? it->second.bannerUnchanged : false;
        uint32_t d = (g_hasMyPos && it != g_merchants.end()) ? SellerEstDistSq(it->second) : static_cast<uint32_t>(i);
        if (i == 0 || (unchanged != bestUnchanged ? !unchanged : d < bestDist)) {
            bestUnchanged = unchanged;
            bestDist = d;
            bestIdx = i;
        }
    }
    uint16_t sid = g_scanQueue[bestIdx];
    g_scanQueue.erase(g_scanQueue.begin() + bestIdx);
    g_inQueue.erase(sid);
    return sid;
}

void PruneScanQueue() {
    if (g_scanQueue.empty()) return;
    std::deque<uint16_t> kept;
    g_inQueue.clear();
    for (uint16_t sid : g_scanQueue) {
        auto it = g_merchants.find(sid);
        if (it != g_merchants.end() && ShouldQueueMerchant(it->second) && !g_inQueue.count(sid)) {
            kept.push_back(sid);
            g_inQueue.insert(sid);
        }
    }
    g_scanQueue.swap(kept);
}

void ReevaluateNearbyMerchants() {
    if ((!g_autoFollow && g_tourPhase == TourPhase::Off) || !g_hasMyPos) return;
    for (auto& [sid, m] : g_merchants) {
        if (!m.active || m.scanned) continue;
        if (m.hasPos && ShouldQueueMerchant(m)) {
            m.failed = false;
            QueueSellerScan(sid);
        }
    }
    PruneScanQueue();
    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
}

void RequestReevaluateNearbyMerchants(bool forceNow = false) {
    uint64_t now = GetTickCount64();
    if (forceNow || g_lastReevalTick == 0 || (now - g_lastReevalTick >= kReevalThrottleMs)) {
        g_lastReevalTick = now;
        g_reevalPending = false;
        ReevaluateNearbyMerchants();
    } else {
        g_reevalPending = true;
    }
}

void FlushStatusBarNow() {
    g_statusDirty = false;
    PruneScanQueue();
    size_t known = 0, buying = 0, scanned = 0, outOfRange = 0, busy = 0, pendingRetry = 0, noPos = 0;
    for (const auto& [sid, m] : g_merchants) {
        if (m.active) {
            ++known;
            if (m.isBuying) ++buying;
            if (!m.hasPos) ++noPos;
            if (m.scanned) ++scanned;
            else if (m.busyTemp || m.busySkip) {
                ++busy;
                bool inRange = (!g_hasMyPos || (m.hasPos && SellerDistSq(m) <= g_maxScanDistSq));
                if (m.busyTemp && !m.busySkip && m.failCount < 3 && m.busyCount < 3 && inRange && (!m.isBuying || g_scanBuy)) {
                    ++pendingRetry;
                }
            } else if (g_hasMyPos && m.hasPos && SellerDistSq(m) > g_maxScanDistSq) {
                ++outOfRange;
            } else if (m.failed && m.failCount >= 3) {
                ++outOfRange;
            }
        }
    }
    size_t scannableLeft = g_scanQueue.size() + (g_scanPhase != ScanPhase::Idle ? 1 : 0);

    wchar_t stateText[160]{};
    if (!g_pipeConnected.load()) {
        DWORD err = g_lastPipeError.load();
        if (err == ERROR_ACCESS_DENIED) {
            wcscpy_s(stateText, L"Erisim engeli (Yonetici acin)");
        } else if (err != 0 && err != ERROR_FILE_NOT_FOUND) {
            swprintf_s(stateText, L"Proxy bekleniyor (err=%lu)...", err);
        } else {
            wcscpy_s(stateText, L"Proxy bekleniyor...");
        }
    } else if (g_tourPhase == TourPhase::WalkingToOpportunity) {
        wcscpy_s(stateText, L"Firsat pazarina gidiliyor...");
    } else if (g_tourPhase == TourPhase::WalkingToWaypoint) {
        swprintf_s(stateText, L"Nokta %zu/%zu'e gidiliyor...", g_tourIdx + 1, std::max<size_t>(1, g_userTourPoints.size()));
    } else if (g_scanPaused) {
        if (scanned == 0 && known > 0) {
            swprintf_s(stateText, L"Hazir ('Taramayi Baslat' / 'Oto-Tur' | Bekleyen: %zu)", scannableLeft);
        } else if (scannableLeft > 0) {
            swprintf_s(stateText, L"Duraklatildi (Kalan: %zu)", scannableLeft);
        } else {
            wcscpy_s(stateText, L"Duraklatildi");
        }
    } else if (known == 0 && scannableLeft == 0) {
        wcscpy_s(stateText, L"Pazar bekleniyor (cevrede aktif pazar yok)");
    } else if (scannableLeft == 0) {
        if (pendingRetry > 0) {
            swprintf_s(stateText, L"Bolge tarandi (%zu mesgul tekrar denenecek)", pendingRetry);
        } else {
            wcscpy_s(stateText, L"Bolge Tamamlandi (Ilerle veya 'Oto-Tur'/'Yeniden Tara')");
        }
    } else if (g_scanPhase == ScanPhase::Idle && (GetTickCount64() - g_lastMoveTick < 600)) {
        swprintf_s(stateText, L"Hareket bekleniyor (Kalan: %zu)", scannableLeft);
    } else {
        swprintf_s(stateText, L"Taraniyor (Kalan: %zu)", scannableLeft);
    }

    wchar_t buf[384]{};
    wchar_t tourPfx[32]{};
    if (g_tourPhase != TourPhase::Off) {
        swprintf_s(tourPfx, L"[Oto-Tur %zu/%zu] ", g_tourIdx + 1, std::max<size_t>(1, g_userTourPoints.size()));
    }
    size_t activeRows = (g_activeTab == 2) ? g_arbRows.size()
        : ((g_activeTab == 3) ? g_misRows.size() : g_rows.size());
    const uint64_t rxOv = g_pipeRxOverflowCount.load(std::memory_order_relaxed);
    wchar_t rxOvBuf[32]{};
    if (rxOv > 0) {
        swprintf_s(rxOvBuf, L"  |  RX-Ovf: %llu", static_cast<unsigned long long>(rxOv));
    }
    swprintf_s(buf,
        L"%s%s%s  |  Pazar: %zu (Buy:%zu)  |  Tarandi: %zu  |  Mesgul: %zu  |  Uzak: %zu  |  Konumsuz: %zu  |  Esya: %zu%s",
        g_multiInstanceDetected ? L"[UYARI: 2. PazarSC acik!] " : L"",
        tourPfx, stateText,
        known, buying, scanned, busy, outOfRange, noPos, activeRows, rxOvBuf);
    SendMessageW(g_statusBar, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(buf));
    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
}

void UpdateStatusBar() {
    g_statusDirty = true;
}

void RebuildListView() {
    uint16_t prevSelSid = 0;
    int prevSelSlot = -1;
    uint32_t prevSelItemId = 0;
    bool hadSel = false;
    if (g_listView) {
        int sel = ListView_GetNextItem(g_listView, -1, LVNI_SELECTED);
        if (sel >= 0 && sel < static_cast<int>(g_rows.size())) {
            prevSelSid = g_rows[static_cast<size_t>(sel)].sellerId;
            prevSelSlot = g_rows[static_cast<size_t>(sel)].slot;
            prevSelItemId = g_rows[static_cast<size_t>(sel)].itemId;
            hadSel = true;
        }
    }
    wchar_t searchW[128]{};
    wchar_t maxPW[64]{};
    GetWindowTextW(g_searchEdit, searchW, 128);
    GetWindowTextW(g_maxPriceEdit, maxPW, 64);

    std::string searchLower = WideToUtf8(searchW);
    for (char& c : searchLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    uint32_t maxPrice = 0;
    if (maxPW[0]) {
        std::string maxPStr = WideToUtf8(maxPW);
        std::string cleaned;
        bool neg = false;
        for (char c : maxPStr) {
            if (c == '-') { neg = true; break; }
            if (c >= '0' && c <= '9') cleaned.push_back(c);
        }
        if (!neg && !cleaned.empty()) {
            char* endp = nullptr;
            unsigned long v = strtoul(cleaned.c_str(), &endp, 10);
            if (endp && *endp == '\0') maxPrice = static_cast<uint32_t>(v);
        }
    }

    g_rows.clear();
    if (g_rows.capacity() < 12288) g_rows.reserve(12288);
    std::unordered_map<uint64_t, size_t> menissahBestIdx;
    std::unordered_map<uint64_t, size_t> menissahCounts;

    for (const auto& [sid, m] : g_merchants) {
        if (!m.active || !m.scanned) continue;
        if (g_activeTab == 0 && m.isBuying) continue;
        if (g_activeTab == 1 && !m.isBuying) continue;
        char sidStr[16]{};
        snprintf(sidStr, sizeof(sidStr), "0x%04X", sid);
        std::string sellerDisp = m.sellerName.empty() ? std::string(sidStr) : (m.sellerName + " (" + sidStr + ")");
        std::string sellerLower = sellerDisp;
        for (char& c : sellerLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        double dist = (g_hasMyPos && m.hasPos)
            ? (sqrt(static_cast<double>(SellerDistSq(m))) / 10.0) : -1.0;

        for (size_t i = 0; i < m.slots.size(); ++i) {
            const auto& sl = m.slots[i];
            if (sl.itemId == 0 || sl.count == 0 || sl.price == 0) continue;
            if (maxPrice > 0 && sl.price > maxPrice) continue;

            std::string dispName = ResolveItemName(sl.itemId);

            if (!searchLower.empty()) {
                char idBuf[32]{};
                snprintf(idBuf, sizeof(idBuf), "%u", sl.itemId);
                std::string nameLower = dispName;
                for (char& c : nameLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                if (nameLower.find(searchLower) == std::string::npos &&
                    std::string(idBuf).find(searchLower) == std::string::npos &&
                    sellerLower.find(searchLower) == std::string::npos) {
                    continue;
                }
            }

            if (g_menissahMode) {
                uint64_t key = (static_cast<uint64_t>(sl.itemId) << 1) | (m.isBuying ? 1ULL : 0ULL);
                menissahCounts[key]++;
                auto bit = menissahBestIdx.find(key);
                if (bit != menissahBestIdx.end()) {
                    DisplayRow& cur = g_rows[bit->second];
                    bool better = m.isBuying ? (sl.price > cur.price) : (sl.price < cur.price);
                    if (better) {
                        cur.sellerId = sid;
                        cur.sellerLabel = sellerDisp;
                        cur.status = m.status;
                        cur.slot = static_cast<int>(i);
                        cur.count = sl.count;
                        cur.durability = sl.durability;
                        cur.price = sl.price;
                        cur.dist = dist;
                        cur.updatedAt = m.updatedAt;
                    }
                    continue;
                }
                menissahBestIdx[key] = g_rows.size();
            }

            DisplayRow r;
            r.sellerId = sid;
            r.sellerLabel = sellerDisp;
            r.side = m.isBuying ? "BUY" : "SELL";
            r.status = m.status;
            r.slot = static_cast<int>(i);
            r.itemId = sl.itemId;
            r.itemName = dispName;
            r.count = sl.count;
            r.durability = sl.durability;
            r.price = sl.price;
            r.dist = dist;
            r.updatedAt = m.updatedAt;
            g_rows.push_back(std::move(r));
        }
    }

    if (g_menissahMode) {
        for (auto& r : g_rows) {
            uint64_t key = (static_cast<uint64_t>(r.itemId) << 1) | ((r.side == "BUY") ? 1ULL : 0ULL);
            size_t cnt = menissahCounts[key];
            if (cnt > 1) {
                r.itemName += "  [" + std::to_string(cnt) + " ilan]";
            }
        }
    }

    std::sort(g_rows.begin(), g_rows.end(), [](const DisplayRow& a, const DisplayRow& b) {
        int cmp = 0;
        switch (g_sortCol) {
        case 0: cmp = _stricmp(a.sellerLabel.c_str(), b.sellerLabel.c_str()); break;
        case 1: cmp = a.side.compare(b.side); break;
        case 2: cmp = a.status.compare(b.status); break;
        case 3: cmp = (a.slot < b.slot) ? -1 : (a.slot > b.slot ? 1 : 0); break;
        case 4: cmp = _stricmp(a.itemName.c_str(), b.itemName.c_str()); break;
        case 5: cmp = (a.itemId < b.itemId) ? -1 : (a.itemId > b.itemId ? 1 : 0); break;
        case 6: cmp = (a.count < b.count) ? -1 : (a.count > b.count ? 1 : 0); break;
        case 7: cmp = (a.durability < b.durability) ? -1 : (a.durability > b.durability ? 1 : 0); break;
        case 8: cmp = (a.price < b.price) ? -1 : (a.price > b.price ? 1 : 0); break;
        case 9: cmp = (a.dist < b.dist) ? -1 : (a.dist > b.dist ? 1 : 0); break;
        case 10: cmp = a.updatedAt.compare(b.updatedAt); break;
        }
        return g_sortAsc ? (cmp < 0) : (cmp > 0);
    });

    ListView_SetItemCountEx(g_listView, static_cast<int>(g_rows.size()), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    if (hadSel && g_listView) {
        int oldSel = ListView_GetNextItem(g_listView, -1, LVNI_SELECTED);
        int newIdx = -1;
        for (size_t i = 0; i < g_rows.size(); ++i) {
            if (g_rows[i].sellerId == prevSelSid && g_rows[i].slot == prevSelSlot && g_rows[i].itemId == prevSelItemId) {
                newIdx = static_cast<int>(i);
                break;
            }
        }
        if (newIdx != oldSel) {
            if (oldSel >= 0) ListView_SetItemState(g_listView, oldSel, 0, LVIS_SELECTED | LVIS_FOCUSED);
            if (newIdx >= 0) ListView_SetItemState(g_listView, newIdx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
        if (newIdx < 0 && g_activeTab <= 1) {
            g_selSellSid = 0;
            g_selBuySid = 0;
        }
    }
    InvalidateRect(g_listView, nullptr, FALSE);
    UpdateStatusBar();
}

void RebuildArbitrageView() {
    uint32_t prevArbItem = 0;
    uint16_t prevArbSell = 0, prevArbBuy = 0;
    bool hadArbSel = false;
    if (g_arbListView) {
        int sel = ListView_GetNextItem(g_arbListView, -1, LVNI_SELECTED);
        if (sel >= 0 && sel < static_cast<int>(g_arbRows.size())) {
            prevArbItem = g_arbRows[static_cast<size_t>(sel)].itemId;
            prevArbSell = g_arbRows[static_cast<size_t>(sel)].sellSid;
            prevArbBuy = g_arbRows[static_cast<size_t>(sel)].buySid;
            hadArbSel = true;
        }
    }
    wchar_t searchW[128]{};
    GetWindowTextW(g_searchEdit, searchW, 128);
    std::string searchLower = WideToUtf8(searchW);
    for (char& c : searchLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));

    struct Agg {
        uint32_t minSell = UINT32_MAX;
        uint16_t sellSid = 0;
        std::string sellLabel;
        std::unordered_map<uint16_t, uint32_t> sellerMinSell;
        uint32_t maxBuy = 0;
        uint16_t buySid = 0;
        std::string buyLabel;
        std::unordered_set<uint16_t> buySids;
    };
    std::unordered_map<uint32_t, Agg> agg;
    for (auto& [sid, m] : g_merchants) {
        m.hasOpportunity = false;
        if (!m.active || !m.scanned) continue;
        char sidStr[16]{};
        snprintf(sidStr, sizeof(sidStr), "0x%04X", sid);
        std::string label = m.sellerName.empty() ? std::string(sidStr) : (m.sellerName + " (" + sidStr + ")");
        if (g_hasMyPos && m.hasPos) {
            char dbuf[24]{};
            snprintf(dbuf, sizeof(dbuf), " [%.0fm]", sqrt(static_cast<double>(SellerDistSq(m))) / 10.0);
            label += dbuf;
        }
        for (const auto& sl : m.slots) {
            if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
            auto& a = agg[sl.itemId];
            if (m.isBuying) {
                a.buySids.insert(sid);
                if (sl.price > a.maxBuy) {
                    a.maxBuy = sl.price;
                    a.buySid = sid;
                    a.buyLabel = label;
                }
            } else {
                auto sit = a.sellerMinSell.find(sid);
                if (sit == a.sellerMinSell.end() || sl.price < sit->second) {
                    a.sellerMinSell[sid] = sl.price;
                }
                if (sl.price < a.minSell) {
                    a.minSell = sl.price;
                    a.sellSid = sid;
                    a.sellLabel = label;
                }
            }
        }
    }

    g_arbRows.clear();
    uint64_t nowGlowTick = GetTickCount64();
    std::unordered_set<uint64_t> activeArbKeys;
    activeArbKeys.reserve(agg.size());
    for (auto& [itemId, a] : agg) {
        if (a.sellerMinSell.empty() || a.buySids.empty()) continue;

        int64_t arbProfit = static_cast<int64_t>(a.maxBuy) - static_cast<int64_t>(a.minSell);
        if (arbProfit < 1000) continue;

        uint64_t arbKey = (static_cast<uint64_t>(itemId) << 32) |
                          (static_cast<uint64_t>(a.sellSid) << 16) |
                          static_cast<uint64_t>(a.buySid);
        activeArbKeys.insert(arbKey);
        auto [fit, inserted] = g_arbFirstSeen.emplace(arbKey, nowGlowTick);
        uint64_t firstSeen = fit->second;

        std::string name = ResolveItemName(itemId);
        if (!searchLower.empty()) {
            char idBuf[32]{};
            snprintf(idBuf, sizeof(idBuf), "%u", itemId);
            std::string nameLower = name;
            for (char& c : nameLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            std::string sellLower = a.sellLabel;
            for (char& c : sellLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            std::string buyLower = a.buyLabel;
            for (char& c : buyLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            if (nameLower.find(searchLower) == std::string::npos &&
                std::string(idBuf).find(searchLower) == std::string::npos &&
                sellLower.find(searchLower) == std::string::npos &&
                buyLower.find(searchLower) == std::string::npos) {
                continue;
            }
        }

        ArbitrageRow r;
        r.itemId = itemId;
        r.itemName = std::move(name);
        r.kind = "BUY > SELL";
        r.sellSid = a.sellSid;
        r.buySid = a.buySid;
        r.minSell = a.minSell;
        r.sellLabel = a.sellLabel;
        r.maxBuy = a.maxBuy;
        r.buyLabel = a.buyLabel;
        r.profit = arbProfit;
        r.profitPct = (a.minSell > 0) ? (static_cast<double>(arbProfit) * 100.0 / static_cast<double>(a.minSell)) : 0.0;
        r.sellCount = a.sellerMinSell.size();
        r.buyCount = a.buySids.size();
        r.firstSeenTick = firstSeen;
        g_arbRows.push_back(std::move(r));
    }
    for (auto it = g_arbFirstSeen.begin(); it != g_arbFirstSeen.end(); ) {
        if (!activeArbKeys.count(it->first)) it = g_arbFirstSeen.erase(it);
        else ++it;
    }

    std::sort(g_arbRows.begin(), g_arbRows.end(), [](const ArbitrageRow& a, const ArbitrageRow& b) {
        int cmp = 0;
        switch (g_arbSortCol) {
        case 0: cmp = _stricmp(a.itemName.c_str(), b.itemName.c_str()); break;
        case 1: cmp = _stricmp(a.kind.c_str(), b.kind.c_str()); break;
        case 2: cmp = (a.minSell < b.minSell) ? -1 : (a.minSell > b.minSell ? 1 : 0); break;
        case 3: cmp = _stricmp(a.sellLabel.c_str(), b.sellLabel.c_str()); break;
        case 4: cmp = (a.maxBuy < b.maxBuy) ? -1 : (a.maxBuy > b.maxBuy ? 1 : 0); break;
        case 5: cmp = _stricmp(a.buyLabel.c_str(), b.buyLabel.c_str()); break;
        case 6: cmp = (a.profit < b.profit) ? -1 : (a.profit > b.profit ? 1 : 0); break;
        case 7: cmp = (a.profitPct < b.profitPct) ? -1 : (a.profitPct > b.profitPct ? 1 : 0); break;
        case 8: {
            size_t sa = a.sellCount + a.buyCount;
            size_t sb = b.sellCount + b.buyCount;
            cmp = (sa < sb) ? -1 : (sa > sb ? 1 : 0);
            break;
        }
        }
        return g_arbSortAsc ? (cmp < 0) : (cmp > 0);
    });

    int64_t bestProfit = 0;
    for (const auto& r : g_arbRows) {
        if (r.profit > bestProfit) bestProfit = r.profit;
    }
    for (auto& [sid, m] : g_merchants) m.hasOpportunity = false;
    for (const auto& r : g_arbRows) {
        if (r.sellSid != 0) {
            auto mit = g_merchants.find(r.sellSid);
            if (mit != g_merchants.end()) mit->second.hasOpportunity = true;
        }
        if (r.buySid != 0) {
            auto mit = g_merchants.find(r.buySid);
            if (mit != g_merchants.end()) mit->second.hasOpportunity = true;
        }
    }
    for (const auto& r : g_misRows) {
        if (r.sellSid != 0) {
            auto mit = g_merchants.find(r.sellSid);
            if (mit != g_merchants.end()) mit->second.hasOpportunity = true;
        }
    }

    if (g_arbSummaryLbl && g_activeTab == 2) {
        wchar_t sbuf[256]{};
        if (g_arbRows.empty()) {
            wcscpy_s(sbuf, L"Buy > Sell: Henuz firsat yok (Ayni esyada Buy > Sell +1.000 Noah gerekir · Vergi haric)");
        } else {
            uint32_t bestU32 = (bestProfit > 0) ? static_cast<uint32_t>(std::min<int64_t>(bestProfit, UINT32_MAX)) : 0u;
            std::wstring bestW = Utf8ToWide(FormatCommas(bestU32));
            swprintf_s(sbuf, L"Buy > Sell: %zu firsat (Vergi haric)  |  En Yuksek Kar: +%s Noah  |  Cift tik: Saticiya Git",
                g_arbRows.size(), bestW.c_str());
        }
        SetWindowTextW(g_arbSummaryLbl, sbuf);
    }

    ListView_SetItemCountEx(g_arbListView, static_cast<int>(g_arbRows.size()), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    if (hadArbSel && g_arbListView) {
        int oldSel = ListView_GetNextItem(g_arbListView, -1, LVNI_SELECTED);
        int newIdx = -1;
        for (size_t i = 0; i < g_arbRows.size(); ++i) {
            if (g_arbRows[i].itemId == prevArbItem && g_arbRows[i].sellSid == prevArbSell && g_arbRows[i].buySid == prevArbBuy) {
                newIdx = static_cast<int>(i);
                break;
            }
        }
        if (newIdx != oldSel) {
            if (oldSel >= 0) ListView_SetItemState(g_arbListView, oldSel, 0, LVIS_SELECTED | LVIS_FOCUSED);
            if (newIdx >= 0) ListView_SetItemState(g_arbListView, newIdx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
        if (newIdx < 0 && g_activeTab == 2) {
            g_selSellSid = 0;
            g_selBuySid = 0;
        }
    }
    InvalidateRect(g_arbListView, nullptr, FALSE);
    if (g_radarHwnd && g_radarMode == 1) InvalidateRect(g_radarHwnd, nullptr, FALSE);
    UpdateStatusBar();
}

void GetSnapSlotPath(int slot, wchar_t* out, size_t cap) {
    swprintf_s(out, cap, L"%spazar_snap_%d.json", g_exeDir, slot);
}

void GetSnapMetaPath(wchar_t* out, size_t cap) {
    swprintf_s(out, cap, L"%spazar_snap_meta.json", g_exeDir);
}

std::string NowDateTimeString() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32]{};
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

bool WriteTextFileAtomic(const wchar_t* targetPath, const std::string& data) {
    std::wstring tmpPath = std::wstring(targetPath) + L".tmp";
    HANDLE hf = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = data.empty() ? TRUE : WriteFile(hf, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    if (ok) ok = FlushFileBuffers(hf);
    CloseHandle(hf);
    if (!ok || written != data.size()) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), targetPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

bool ReadTextFileBounded(const wchar_t* path, std::string& out) {
    out.clear();
    HANDLE hf = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(hf, &li) || li.QuadPart <= 0 || li.QuadPart > 64LL * 1024 * 1024) {
        CloseHandle(hf);
        return false;
    }
    out.resize(static_cast<size_t>(li.QuadPart));
    DWORD read = 0;
    BOOL ok = ReadFile(hf, out.data(), static_cast<DWORD>(out.size()), &read, nullptr);
    CloseHandle(hf);
    if (!ok || read != out.size()) {
        out.clear();
        return false;
    }
    return true;
}

struct JsonCursor {
    const std::string& s;
    size_t pos = 0;

    void SkipWs() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) ++pos;
    }
    char Peek() { SkipWs(); return (pos < s.size()) ? s[pos] : '\0'; }
    bool Consume(char ch) {
        SkipWs();
        if (pos < s.size() && s[pos] == ch) { ++pos; return true; }
        return false;
    }
    bool ParseString(std::string& out) {
        out.clear();
        if (!Consume('"')) return false;
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= s.size()) return false;
                char esc = s[pos++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos + 4 > s.size()) return false;
                    uint32_t cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = s[pos++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<uint32_t>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<uint32_t>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<uint32_t>(h - 'A' + 10);
                        else return false;
                    }
                    if (cp < 0x80) out.push_back(static_cast<char>(cp));
                    else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool ParseUInt64(uint64_t& out) {
        SkipWs();
        if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
        uint64_t val = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            uint64_t d = static_cast<uint64_t>(s[pos++] - '0');
            if (val > (UINT64_MAX - d) / 10ULL) return false;
            val = val * 10ULL + d;
        }
        out = val;
        return true;
    }
    bool ParseUInt32(uint32_t& out) {
        uint64_t v = 0;
        if (!ParseUInt64(v) || v > UINT32_MAX) return false;
        out = static_cast<uint32_t>(v);
        return true;
    }
    bool ParseBool(bool& out) {
        SkipWs();
        if (s.compare(pos, 4, "true") == 0) { pos += 4; out = true; return true; }
        if (s.compare(pos, 5, "false") == 0) { pos += 5; out = false; return true; }
        return false;
    }
    bool SkipValue(int depth = 0) {
        if (depth >= 64) return false;
        char ch = Peek();
        if (ch == '"') { std::string dummy; return ParseString(dummy); }
        if (ch == '{') {
            Consume('{');
            if (Consume('}')) return true;
            while (true) {
                std::string k;
                if (!ParseString(k) || !Consume(':') || !SkipValue(depth + 1)) return false;
                if (Consume(',')) continue;
                return Consume('}');
            }
        }
        if (ch == '[') {
            Consume('[');
            if (Consume(']')) return true;
            while (true) {
                if (!SkipValue(depth + 1)) return false;
                if (Consume(',')) continue;
                return Consume(']');
            }
        }
        if (ch == 't') { bool b = false; return ParseBool(b); }
        if (ch == 'f') { bool b = false; return ParseBool(b); }
        if (s.compare(pos, 4, "null") == 0) { pos += 4; return true; }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            if (s[pos] == '-') ++pos;
            while (pos < s.size() && ((s[pos] >= '0' && s[pos] <= '9') || s[pos] == '.' || s[pos] == 'e' || s[pos] == 'E' || s[pos] == '+' || s[pos] == '-')) ++pos;
            return true;
        }
        return false;
    }
};

inline void Fnv1aMixBytes(uint64_t& h, const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
}

uint64_t ComputeSnapshotContentHash(const MarketSnapshot& snap) {
    struct CanonMerchant {
        uint16_t sellerId;
        uint8_t isBuying;
        std::vector<MerchantSlot> slots;
    };
    std::vector<CanonMerchant> sorted;
    sorted.reserve(snap.merchants.size());
    for (const auto& m : snap.merchants) {
        CanonMerchant cm;
        cm.sellerId = m.sellerId;
        cm.isBuying = m.isBuying ? 1 : 0;
        for (const auto& sl : m.slots) {
            if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
            cm.slots.push_back(sl);
        }
        if (cm.slots.empty()) continue;
        std::sort(cm.slots.begin(), cm.slots.end(), [](const MerchantSlot& a, const MerchantSlot& b) {
            if (a.itemId != b.itemId) return a.itemId < b.itemId;
            if (a.count != b.count) return a.count < b.count;
            return a.price < b.price;
        });
        sorted.push_back(std::move(cm));
    }
    std::sort(sorted.begin(), sorted.end(), [](const CanonMerchant& a, const CanonMerchant& b) {
        if (a.sellerId != b.sellerId) return a.sellerId < b.sellerId;
        return a.isBuying < b.isBuying;
    });
    uint64_t h = 14695981039346656037ULL;
    uint32_t mCount = static_cast<uint32_t>(sorted.size());
    Fnv1aMixBytes(h, &mCount, sizeof(mCount));
    for (const auto& cm : sorted) {
        Fnv1aMixBytes(h, &cm.sellerId, sizeof(cm.sellerId));
        Fnv1aMixBytes(h, &cm.isBuying, sizeof(cm.isBuying));
        uint32_t sCount = static_cast<uint32_t>(cm.slots.size());
        Fnv1aMixBytes(h, &sCount, sizeof(sCount));
        for (const auto& sl : cm.slots) {
            Fnv1aMixBytes(h, &sl.itemId, sizeof(sl.itemId));
            Fnv1aMixBytes(h, &sl.count, sizeof(sl.count));
            Fnv1aMixBytes(h, &sl.price, sizeof(sl.price));
        }
    }
    return h;
}

std::string SerializeMarketSnapshot(const MarketSnapshot& snap) {
    std::string out;
    out.reserve(snap.merchants.size() * 1024 + 256);
    out += "{\n";
    char hdr[256]{};
    snprintf(hdr, sizeof(hdr),
        "  \"version\": %d,\n  \"slot\": %d,\n  \"seq\": %llu,\n  \"content_hash\": %llu,\n  \"saved_at\": \"%s\",\n  \"merchants\": [\n",
        snap.version, snap.slot, static_cast<unsigned long long>(snap.seq),
        static_cast<unsigned long long>(snap.contentHash), JsonEscape(snap.savedAt).c_str());
    out += hdr;
    for (size_t mi = 0; mi < snap.merchants.size(); ++mi) {
        const auto& m = snap.merchants[mi];
        char mhdr[1024]{};
        snprintf(mhdr, sizeof(mhdr),
            "    {\"seller_id\": %u, \"seller_name\": \"%s\", \"is_buying\": %s, \"has_pos\": %s, \"pos_x\": %u, \"pos_z\": %u, \"status\": \"%s\", \"updated_at\": \"%s\", \"slots\": [",
            m.sellerId, JsonEscape(m.sellerName).c_str(), m.isBuying ? "true" : "false",
            m.hasPos ? "true" : "false", m.posX, m.posZ,
            JsonEscape(m.status).c_str(), JsonEscape(m.updatedAt).c_str());
        out += mhdr;
        for (size_t si = 0; si < m.slots.size(); ++si) {
            const auto& sl = m.slots[si];
            char sb[128]{};
            snprintf(sb, sizeof(sb), "%s{\"item_id\": %u, \"count\": %u, \"durability\": %u, \"price\": %u}",
                (si > 0 ? ", " : ""), sl.itemId, sl.count, sl.durability, sl.price);
            out += sb;
        }
        out += (mi + 1 < snap.merchants.size()) ? "]},\n" : "]}\n";
    }
    out += "  ]\n}\n";
    return out;
}

bool ParseMarketSnapshot(const std::string& json, MarketSnapshot& snap) {
    snap = MarketSnapshot{};
    size_t bomPos = 0;
    if (json.size() >= 3 && static_cast<uint8_t>(json[0]) == 0xEF &&
        static_cast<uint8_t>(json[1]) == 0xBB && static_cast<uint8_t>(json[2]) == 0xBF) {
        bomPos = 3;
    }
    JsonCursor jc{ json, bomPos };
    if (!jc.Consume('{')) return false;
    bool gotVersion = false, gotSlot = false, gotMerchants = false;
    if (!jc.Consume('}')) {
        while (true) {
            std::string key;
            if (!jc.ParseString(key) || !jc.Consume(':')) return false;
            if (key == "version") {
                uint32_t v = 0;
                if (!jc.ParseUInt32(v) || v != 1) return false;
                snap.version = 1; gotVersion = true;
            } else if (key == "slot") {
                uint32_t sl = 0;
                if (!jc.ParseUInt32(sl) || sl < 1 || sl > 2) return false;
                snap.slot = static_cast<int>(sl); gotSlot = true;
            } else if (key == "seq") {
                if (!jc.ParseUInt64(snap.seq)) return false;
            } else if (key == "content_hash") {
                if (!jc.ParseUInt64(snap.contentHash)) return false;
            } else if (key == "saved_at") {
                if (!jc.ParseString(snap.savedAt)) return false;
            } else if (key == "merchants") {
                if (!jc.Consume('[')) return false;
                if (!jc.Consume(']')) {
                    while (true) {
                        if (snap.merchants.size() >= 20000) return false;
                        if (!jc.Consume('{')) return false;
                        SnapshotMerchant sm;
                        if (!jc.Consume('}')) {
                            while (true) {
                                std::string mk;
                                if (!jc.ParseString(mk) || !jc.Consume(':')) return false;
                                if (mk == "seller_id") {
                                    uint32_t sid = 0;
                                    if (!jc.ParseUInt32(sid) || sid > 0xFFFFu) return false;
                                    sm.sellerId = static_cast<uint16_t>(sid);
                                } else if (mk == "seller_name") {
                                    if (!jc.ParseString(sm.sellerName)) return false;
                                } else if (mk == "is_buying") {
                                    if (!jc.ParseBool(sm.isBuying)) return false;
                                } else if (mk == "has_pos") {
                                    if (!jc.ParseBool(sm.hasPos)) return false;
                                } else if (mk == "pos_x") {
                                    uint32_t px = 0;
                                    if (!jc.ParseUInt32(px) || px > 0xFFFFu) return false;
                                    sm.posX = static_cast<uint16_t>(px);
                                } else if (mk == "pos_z") {
                                    uint32_t pz = 0;
                                    if (!jc.ParseUInt32(pz) || pz > 0xFFFFu) return false;
                                    sm.posZ = static_cast<uint16_t>(pz);
                                } else if (mk == "status") {
                                    if (!jc.ParseString(sm.status)) return false;
                                } else if (mk == "updated_at") {
                                    if (!jc.ParseString(sm.updatedAt)) return false;
                                } else if (mk == "slots") {
                                    if (!jc.Consume('[')) return false;
                                    if (!jc.Consume(']')) {
                                        while (true) {
                                            if (sm.slots.size() >= 64) return false;
                                            if (!jc.Consume('{')) return false;
                                            MerchantSlot slot;
                                            if (!jc.Consume('}')) {
                                                while (true) {
                                                    std::string sk;
                                                    if (!jc.ParseString(sk) || !jc.Consume(':')) return false;
                                                    if (sk == "item_id") { if (!jc.ParseUInt32(slot.itemId)) return false; }
                                                    else if (sk == "count") { uint32_t c = 0; if (!jc.ParseUInt32(c) || c > 0xFFFFu) return false; slot.count = static_cast<uint16_t>(c); }
                                                    else if (sk == "durability") { uint32_t d = 0; if (!jc.ParseUInt32(d) || d > 0xFFFFu) return false; slot.durability = static_cast<uint16_t>(d); }
                                                    else if (sk == "price") { if (!jc.ParseUInt32(slot.price)) return false; }
                                                    else { if (!jc.SkipValue()) return false; }
                                                    if (jc.Consume(',')) continue;
                                                    if (!jc.Consume('}')) return false;
                                                    break;
                                                }
                                            }
                                            if (slot.itemId != 0 && slot.price > 0 && slot.count > 0) {
                                                sm.slots.push_back(slot);
                                                snap.totalItemCount++;
                                            }
                                            if (jc.Consume(',')) continue;
                                            if (!jc.Consume(']')) return false;
                                            break;
                                        }
                                    }
                                } else {
                                    if (!jc.SkipValue()) return false;
                                }
                                if (jc.Consume(',')) continue;
                                if (!jc.Consume('}')) return false;
                                break;
                            }
                        }
                        if (!sm.isBuying) {
                            for (const auto& sl : sm.slots) {
                                auto it = snap.minSellByItem.find(sl.itemId);
                                if (it == snap.minSellByItem.end() || sl.price < it->second) {
                                    snap.minSellByItem[sl.itemId] = sl.price;
                                }
                            }
                        }
                        snap.merchants.push_back(std::move(sm));
                        if (jc.Consume(',')) continue;
                        if (!jc.Consume(']')) return false;
                        break;
                    }
                }
                gotMerchants = true;
            } else {
                if (!jc.SkipValue()) return false;
            }
            if (jc.Consume(',')) continue;
            if (!jc.Consume('}')) return false;
            break;
        }
    }
    if (!(gotVersion && gotSlot && gotMerchants)) return false;
    if (snap.contentHash == 0 && !snap.merchants.empty()) {
        snap.contentHash = ComputeSnapshotContentHash(snap);
    }
    return true;
}

bool LoadMarketSnapshotSlot(int slot, MarketSnapshot& out) {
    if (slot < 1 || slot > 2) return false;
    wchar_t path[MAX_PATH]{};
    GetSnapSlotPath(slot, path, MAX_PATH);
    std::string raw;
    if (!ReadTextFileBounded(path, raw)) return false;
    return ParseMarketSnapshot(raw, out);
}

bool SaveSnapshotMeta() {
    wchar_t path[MAX_PATH]{};
    GetSnapMetaPath(path, MAX_PATH);
    char buf[320]{};
    snprintf(buf, sizeof(buf),
        "{\"version\":1,\"last_slot\":%d,\"next_slot\":%d,\"seq\":%llu,\"content_hash\":%llu,\"last_saved_at\":\"%s\"}\n",
        g_snapMeta.lastSlot, g_snapMeta.nextSlot,
        static_cast<unsigned long long>(g_snapMeta.seq),
        static_cast<unsigned long long>(g_snapMeta.contentHash),
        JsonEscape(g_snapMeta.lastSavedAt).c_str());
    return WriteTextFileAtomic(path, buf);
}

void LoadSnapshotMeta() {
    g_snapMeta = SnapshotMeta{};
    wchar_t path[MAX_PATH]{};
    GetSnapMetaPath(path, MAX_PATH);
    std::string raw;
    bool ok = false;
    if (ReadTextFileBounded(path, raw)) {
        size_t bomPos = 0;
        if (raw.size() >= 3 && static_cast<uint8_t>(raw[0]) == 0xEF &&
            static_cast<uint8_t>(raw[1]) == 0xBB && static_cast<uint8_t>(raw[2]) == 0xBF) {
            bomPos = 3;
        }
        JsonCursor jc{ raw, bomPos };
        if (jc.Consume('{')) {
            SnapshotMeta m;
            bool gotV = false;
            if (!jc.Consume('}')) {
                while (true) {
                    std::string k;
                    if (!jc.ParseString(k) || !jc.Consume(':')) { ok = false; break; }
                    if (k == "version") { uint32_t v = 0; if (!jc.ParseUInt32(v) || v != 1) break; gotV = true; }
                    else if (k == "last_slot") { uint32_t v = 0; if (!jc.ParseUInt32(v) || v > 2) break; m.lastSlot = static_cast<int>(v); }
                    else if (k == "next_slot") { uint32_t v = 0; if (!jc.ParseUInt32(v) || v < 1 || v > 2) break; m.nextSlot = static_cast<int>(v); }
                    else if (k == "seq") { if (!jc.ParseUInt64(m.seq)) break; }
                    else if (k == "content_hash") { if (!jc.ParseUInt64(m.contentHash)) break; }
                    else if (k == "last_saved_at") { if (!jc.ParseString(m.lastSavedAt)) break; }
                    else { if (!jc.SkipValue()) break; }
                    if (jc.Consume(',')) continue;
                    if (jc.Consume('}')) { ok = gotV; break; }
                    break;
                }
            }
            if (ok) {
                if (m.lastSlot >= 1 && m.lastSlot <= 2) m.nextSlot = (m.lastSlot % 2) + 1;
                g_snapMeta = std::move(m);
                if (g_snapMeta.lastSlot >= 1 && g_snapMeta.lastSlot <= 2) {
                    MarketSnapshot prevSnap;
                    if (LoadMarketSnapshotSlot(g_snapMeta.lastSlot, prevSnap)) {
                        g_prevCompare.minSellByItem = std::move(prevSnap.minSellByItem);
                        g_prevCompare.source = PrevCompareSource::SnapshotSave;
                        g_prevCompare.slot = g_snapMeta.lastSlot;
                        g_prevCompare.seq = prevSnap.seq;
                        g_prevCompare.savedAt = prevSnap.savedAt;
                    }
                }
            }
        }
    }
    if (!ok) {
        uint64_t bestSeq = 0, bestHash = 0;
        int bestSlot = 0;
        std::string bestTime;
        MarketSnapshot bestSnap;
        for (int sl = 1; sl <= 2; ++sl) {
            MarketSnapshot snap;
            if (LoadMarketSnapshotSlot(sl, snap) && snap.seq >= bestSeq) {
                bestSeq = snap.seq;
                bestHash = snap.contentHash;
                bestSlot = sl;
                bestTime = snap.savedAt;
                bestSnap = std::move(snap);
            }
        }
        if (bestSlot != 0) {
            g_snapMeta.lastSlot = bestSlot;
            g_snapMeta.nextSlot = (bestSlot % 2) + 1;
            g_snapMeta.seq = bestSeq;
            g_snapMeta.contentHash = bestHash;
            g_snapMeta.lastSavedAt = bestTime;
            g_prevCompare.minSellByItem = std::move(bestSnap.minSellByItem);
            g_prevCompare.source = PrevCompareSource::SnapshotSave;
            g_prevCompare.slot = bestSlot;
            g_prevCompare.seq = bestSeq;
            g_prevCompare.savedAt = bestTime;
        }
    }
}

void UpdateMisSlotLabel() {
    if (!g_lblMisSlot) return;
    wchar_t buf[256]{};
    int nextSl = (g_snapMeta.nextSlot >= 1 && g_snapMeta.nextSlot <= 2) ? g_snapMeta.nextSlot : 1;
    if (g_prevCompare.source == PrevCompareSource::SnapshotSave) {
        swprintf_s(buf, L"Siradaki Kayit: Slot %d/2 | Karsilastirilan: Slot %d (%s, %zu esya)",
            nextSl, g_prevCompare.slot, Utf8ToWide(g_prevCompare.savedAt).c_str(), g_prevCompare.minSellByItem.size());
    } else if (g_snapMeta.lastSlot >= 1 && g_snapMeta.lastSlot <= 2) {
        swprintf_s(buf, L"Siradaki Kayit: Slot %d/2 | Son Kayit: Slot %d (%s)",
            nextSl, g_snapMeta.lastSlot, Utf8ToWide(g_snapMeta.lastSavedAt).c_str());
    } else {
        swprintf_s(buf, L"Siradaki Kayit: Slot %d/2 | Henuz kayit yok", nextSl);
    }
    SetWindowTextW(g_lblMisSlot, buf);
}

bool SnapshotCurrentScanToPrev() {
    std::unordered_map<uint32_t, uint32_t> nextPrev;
    for (const auto& [sid, m] : g_merchants) {
        if (!m.active || !m.scanned || m.isBuying) continue;
        for (const auto& sl : m.slots) {
            if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
            auto it = nextPrev.find(sl.itemId);
            if (it == nextPrev.end() || sl.price < it->second) {
                nextPrev[sl.itemId] = sl.price;
            }
        }
    }
    if (nextPrev.empty()) return false;
    g_prevCompare.source = PrevCompareSource::MemoryReset;
    g_prevCompare.slot = 0;
    g_prevCompare.seq = 0;
    g_prevCompare.savedAt = NowDateTimeString();
    g_prevCompare.minSellByItem.swap(nextPrev);
    g_misFirstSeen.clear();
    UpdateMisSlotLabel();
    return true;
}

void RebuildMispricedView();

std::string NormalizeIgnoreKey(const std::string& raw) {
    size_t a = 0, b = raw.size();
    while (a < b && (raw[a] == ' ' || raw[a] == '\t' || raw[a] == '\r' || raw[a] == '\n')) ++a;
    while (b > a && (raw[b - 1] == ' ' || raw[b - 1] == '\t' || raw[b - 1] == '\r' || raw[b - 1] == '\n')) --b;
    std::string s = raw.substr(a, b - a);
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string ExtractItemGroupDisplay(uint32_t itemId, const std::string& resolvedName) {
    std::string base = resolvedName;
    for (const char* marker : { " (Adil)", "(+", " (Reb", " [#" }) {
        size_t pos = base.find(marker);
        if (pos != std::string::npos && pos > 0) {
            base.resize(pos);
        }
    }
    while (!base.empty() && (base.back() == ' ' || base.back() == '\t')) base.pop_back();
    size_t first = base.find_first_not_of(" \t");
    if (first != std::string::npos && first > 0) base = base.substr(first);
    if (base.empty() || base.rfind("Item#", 0) == 0) {
        if (itemId == 0) return std::string();
        return "idgroup:" + std::to_string(itemId / 1000u);
    }
    return base;
}

std::string ExtractItemGroupKey(uint32_t itemId, const std::string& resolvedName) {
    return NormalizeIgnoreKey(ExtractItemGroupDisplay(itemId, resolvedName));
}

bool MatchWildcardGlob(const std::string& pat, const std::string& txt) {
    size_t pi = 0, ti = 0, starIdx = std::string::npos, matchIdx = 0;
    while (ti < txt.size()) {
        if (pi < pat.size() && pat[pi] == txt[ti]) {
            ++pi;
            ++ti;
        } else if (pi < pat.size() && pat[pi] == '*') {
            starIdx = pi++;
            matchIdx = ti;
        } else if (starIdx != std::string::npos) {
            pi = starIdx + 1;
            ti = ++matchIdx;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

bool IsMispricedItemIgnored(uint32_t itemId, const std::string& resolvedName) {
    if (g_misIgnoredGroups.empty()) return false;
    char idKey[32]{};
    snprintf(idKey, sizeof(idKey), "id:%u", itemId);
    if (g_misIgnoredSet.count(idKey)) return true;
    std::string grp = ExtractItemGroupKey(itemId, resolvedName);
    if (!grp.empty() && g_misIgnoredSet.count(grp)) return true;

    std::string lowerName;
    bool builtLower = false;
    for (const auto& entry : g_misIgnoredGroups) {
        if (entry.find('*') != std::string::npos) {
            if (!builtLower) {
                lowerName = resolvedName;
                for (char& c : lowerName) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                builtLower = true;
            }
            if (MatchWildcardGlob(entry, lowerName)) return true;
        }
    }
    return false;
}

void UpdateMisIgnoreButton() {
    if (!g_btnMisClrIgn) return;
    wchar_t buf[48]{};
    swprintf_s(buf, L"Gizli (%zu)", g_misIgnoredGroups.size());
    SetWindowTextW(g_btnMisClrIgn, buf);
}

void SaveMispricedIgnoreFile() {
    if (!g_misIgnorePath[0]) return;
    std::string out = "# Yanlis Fiyat gizli item gruplari (satir basina 1 grup, *kelime* veya id:12345)\n";
    for (const auto& g : g_misIgnoredGroups) {
        out += g;
        out += "\n";
    }
    WriteTextFileAtomic(g_misIgnorePath, out);
}

void LoadMispricedIgnoreFile(const wchar_t* path) {
    g_misIgnoredGroups.clear();
    g_misIgnoredSet.clear();
    if (!path || !path[0]) return;
    std::string raw;
    if (!ReadTextFileBounded(path, raw)) return;
    size_t pos = 0;
    if (raw.size() >= 3 && static_cast<uint8_t>(raw[0]) == 0xEF &&
        static_cast<uint8_t>(raw[1]) == 0xBB && static_cast<uint8_t>(raw[2]) == 0xBF) {
        pos = 3;
    }
    while (pos < raw.size()) {
        size_t nl = raw.find('\n', pos);
        if (nl == std::string::npos) nl = raw.size();
        std::string line = NormalizeIgnoreKey(raw.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (g_misIgnoredSet.insert(line).second) {
            g_misIgnoredGroups.push_back(std::move(line));
        }
    }
}

bool AddMispricedIgnoreEntry(const std::string& rawKey) {
    std::string key = NormalizeIgnoreKey(rawKey);
    if (key.empty()) return false;
    bool added = g_misIgnoredSet.insert(key).second;
    if (added) {
        g_misIgnoredGroups.push_back(key);
        SaveMispricedIgnoreFile();
        UpdateMisIgnoreButton();
    }
    RebuildMispricedView();
    return added;
}

bool RemoveMispricedIgnoreEntry(const std::string& rawKey) {
    std::string key = NormalizeIgnoreKey(rawKey);
    if (key.empty() || !g_misIgnoredSet.erase(key)) return false;
    g_misIgnoredGroups.erase(std::remove(g_misIgnoredGroups.begin(), g_misIgnoredGroups.end(), key), g_misIgnoredGroups.end());
    SaveMispricedIgnoreFile();
    UpdateMisIgnoreButton();
    RebuildMispricedView();
    return true;
}

void ClearMispricedIgnores() {
    g_misIgnoredGroups.clear();
    g_misIgnoredSet.clear();
    SaveMispricedIgnoreFile();
    UpdateMisIgnoreButton();
    RebuildMispricedView();
}

void HideSelectedMispricedGroup() {
    if (!g_misListView) return;
    int sel = ListView_GetNextItem(g_misListView, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= static_cast<int>(g_misRows.size())) {
        if (g_lblMisSlot) SetWindowTextW(g_lblMisSlot, L"Once Yanlis Fiyat listesinden bir satir secin.");
        return;
    }
    uint32_t itemId = g_misRows[static_cast<size_t>(sel)].itemId;
    std::string name = g_misRows[static_cast<size_t>(sel)].itemName;
    std::string disp = ExtractItemGroupDisplay(itemId, name);
    std::string key = NormalizeIgnoreKey(disp);
    AddMispricedIgnoreEntry(key);
    if (g_lblMisSlot) {
        std::wstring msg = L"Grup gizlendi: " + Utf8ToWide(disp) +
            L" (Toplam gizli: " + std::to_wstring(g_misIgnoredGroups.size()) + L")";
        SetWindowTextW(g_lblMisSlot, msg.c_str());
    }
}

bool HandleSnapshotSaveClick(HWND hwnd, bool showAlert = true) {
    MarketSnapshot curSnap;
    curSnap.version = 1;
    curSnap.savedAt = NowDateTimeString();
    for (const auto& [sid, m] : g_merchants) {
        if (!m.active || !m.scanned) continue;
        SnapshotMerchant sm;
        sm.sellerId = sid;
        sm.sellerName = m.sellerName;
        sm.isBuying = m.isBuying;
        sm.hasPos = m.hasPos;
        sm.posX = m.posX;
        sm.posZ = m.posZ;
        sm.status = m.status;
        sm.updatedAt = m.updatedAt;
        for (const auto& sl : m.slots) {
            if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
            sm.slots.push_back(sl);
            curSnap.totalItemCount++;
            if (!sm.isBuying) {
                auto it = curSnap.minSellByItem.find(sl.itemId);
                if (it == curSnap.minSellByItem.end() || sl.price < it->second) {
                    curSnap.minSellByItem[sl.itemId] = sl.price;
                }
            }
        }
        if (!sm.slots.empty()) curSnap.merchants.push_back(std::move(sm));
    }
    if (curSnap.merchants.empty() || curSnap.totalItemCount == 0) {
        if (g_lblMisSlot) SetWindowTextW(g_lblMisSlot, L"Hata: Kaydedilecek taranmis pazar verisi yok.");
        if (showAlert && !g_isTestPipeMode) {
            MessageBoxW(hwnd, L"Kaydedilecek taranmis pazar verisi yok.", L"Kaydet & Karsilastir", MB_OK | MB_ICONINFORMATION);
        }
        return false;
    }

    curSnap.contentHash = ComputeSnapshotContentHash(curSnap);

    int targetSlot = (g_snapMeta.nextSlot >= 1 && g_snapMeta.nextSlot <= 2) ? g_snapMeta.nextSlot : 1;
    int prevSlot = (g_snapMeta.lastSlot >= 1 && g_snapMeta.lastSlot <= 2) ? g_snapMeta.lastSlot : 0;

    MarketSnapshot prevSnap;
    bool hasPrev = (prevSlot != 0) && LoadMarketSnapshotSlot(prevSlot, prevSnap);

    if (hasPrev) {
        uint64_t prevHash = (prevSnap.contentHash != 0) ? prevSnap.contentHash : ComputeSnapshotContentHash(prevSnap);
        if (prevHash != 0 && curSnap.contentHash == prevHash) {
            const wchar_t* dupMsg = L"Hata: Bu tarama zaten son kayitla ayni! Ayni JSON dosyasi tekrar kaydedilmedi.";
            if (g_lblMisSlot) SetWindowTextW(g_lblMisSlot, dupMsg);
            if (g_arbSummaryLbl && g_activeTab == kTabMispriced) SetWindowTextW(g_arbSummaryLbl, dupMsg);
            MessageBeep(MB_ICONHAND);
            if (showAlert && !g_isTestPipeMode) {
                MessageBoxW(hwnd, dupMsg, L"Hata - Ayni Kayit", MB_OK | MB_ICONERROR);
            }
            return false;
        }
    }

    curSnap.slot = targetSlot;
    curSnap.seq = g_snapMeta.seq + 1;
    wchar_t slotPath[MAX_PATH]{};
    GetSnapSlotPath(targetSlot, slotPath, MAX_PATH);
    if (!WriteTextFileAtomic(slotPath, SerializeMarketSnapshot(curSnap))) {
        if (showAlert && !g_isTestPipeMode) {
            MessageBoxW(hwnd, L"Snapshot JSON dosyasi yazilamadi!", L"Hata", MB_OK | MB_ICONERROR);
        }
        return false;
    }

    g_snapMeta.lastSlot = targetSlot;
    g_snapMeta.nextSlot = (targetSlot % 2) + 1;
    g_snapMeta.seq = curSnap.seq;
    g_snapMeta.contentHash = curSnap.contentHash;
    g_snapMeta.lastSavedAt = curSnap.savedAt;
    SaveSnapshotMeta();

    if (hasPrev) {
        g_prevCompare.source = PrevCompareSource::SnapshotSave;
        g_prevCompare.slot = prevSnap.slot;
        g_prevCompare.seq = prevSnap.seq;
        g_prevCompare.savedAt = prevSnap.savedAt;
        g_prevCompare.minSellByItem = std::move(prevSnap.minSellByItem);
    } else {
        g_prevCompare = PrevCompareState{};
    }
    g_misFirstSeen.clear();
    UpdateMisSlotLabel();
    RebuildMispricedView();
    return true;
}

inline bool IsFairDealRow(const MispricedRow& r) {
    static constexpr const char kFairSuffix[] = " (Adil)";
    constexpr size_t kSuffixLen = sizeof(kFairSuffix) - 1;
    return r.itemName.size() >= kSuffixLen &&
           r.itemName.compare(r.itemName.size() - kSuffixLen, kSuffixLen, kFairSuffix) == 0;
}

inline FairStat ComputeFairStat(const HistStat& hs) {
    FairStat fs;
    if (hs.count < faircfg::kMinSamplesForStats) return fs;

    std::vector<uint32_t> v;
    v.reserve(hs.count);
    for (uint16_t i = 0; i < hs.count; ++i) {
        uint32_t p = hs.sellRing[i];
        if (p > 0) v.push_back(p);
    }
    if (v.size() < faircfg::kMinSamplesForStats) return fs;

    std::sort(v.begin(), v.end());
    auto medianOf = [](const std::vector<uint32_t>& a) -> uint32_t {
        if (a.empty()) return 0;
        size_t n = a.size();
        return (n & 1u) ? a[n / 2]
                        : static_cast<uint32_t>(
                              (static_cast<uint64_t>(a[n / 2 - 1]) + a[n / 2]) / 2ULL);
    };

    uint32_t rawMedian = medianOf(v);
    if (rawMedian == 0) return fs;

    std::vector<uint32_t> f;
    f.reserve(v.size());
    const double lo = static_cast<double>(rawMedian) * faircfg::kOutlierLowFactor;
    const double hi = static_cast<double>(rawMedian) * faircfg::kOutlierHighFactor;
    for (uint32_t p : v) {
        if (static_cast<double>(p) >= lo && static_cast<double>(p) <= hi) {
            f.push_back(p);
        }
    }
    if (f.size() < faircfg::kMinSamplesForStats) f = v;

    uint32_t median = medianOf(f);
    if (median == 0) return fs;

    size_t n = f.size();
    uint32_t p25 = f[static_cast<size_t>(static_cast<double>(n) * 0.25)];
    uint32_t p75 = f[std::min(n - 1, static_cast<size_t>(static_cast<double>(n) * 0.75))];

    size_t trim = static_cast<size_t>(static_cast<double>(n) * faircfg::kTrimRatio);
    size_t lo_i = trim;
    size_t hi_i = (n > trim) ? (n - trim) : n;
    if (hi_i <= lo_i) { lo_i = 0; hi_i = n; }
    uint64_t sum = 0;
    size_t cnt = 0;
    for (size_t i = lo_i; i < hi_i; ++i) { sum += f[i]; ++cnt; }
    uint32_t trimmedMean = cnt ? static_cast<uint32_t>(sum / cnt) : median;

    uint32_t fair = median;
    {
        uint32_t a = std::min(median, trimmedMean);
        uint32_t b = std::max(median, trimmedMean);
        if (b > 0 && (static_cast<double>(b - a) / static_cast<double>(b)) > 0.20) fair = a;
    }

    double volatility = (median > 0)
        ? (static_cast<double>(p75 - p25) / static_cast<double>(median))
        : 0.0;
    double sampleScore = std::min(1.0, static_cast<double>(n) / 40.0);
    double volPenalty  = std::min(1.0, volatility / 0.80);
    double confidence  = std::clamp(sampleScore * (1.0 - 0.45 * volPenalty), 0.0, 1.0);

    fs.valid       = true;
    fs.sampleCount = static_cast<uint32_t>(n);
    fs.median      = median;
    fs.trimmedMean = trimmedMean;
    fs.fairPrice   = fair;
    fs.p25         = p25;
    fs.p75         = p75;
    fs.volatility  = volatility;
    fs.confidence  = confidence;
    return fs;
}

inline void AppendFairDeals(std::vector<MispricedRow>& rows,
                            std::unordered_map<uint64_t, uint64_t>& firstSeenMap,
                            std::unordered_set<uint64_t>& activeMisKeys,
                            const std::string& searchLower,
                            uint64_t nowTick) {
    std::unordered_set<uint32_t> already;
    already.reserve(rows.size() * 2 + 16);
    for (const auto& r : rows) {
        if (!IsFairDealRow(r)) {
            already.insert(r.itemId);
        }
    }

    struct Best {
        uint32_t cur  = 0;
        uint32_t fair = 0;
        uint32_t diff = 0;
        uint16_t sid  = 0;
        double   pct  = 0.0;
        std::string sellerLabel;
    };
    std::unordered_map<uint32_t, Best> best;
    std::unordered_map<uint32_t, FairStat> fairCache;

    for (const auto& [sid, m] : g_merchants) {
        if (!m.active || !m.scanned || m.isBuying) continue;
        char sidStr[16]{};
        snprintf(sidStr, sizeof(sidStr), "0x%04X", sid);
        std::string mLabel = m.sellerName.empty() ? std::string(sidStr) : (m.sellerName + " (" + sidStr + ")");
        if (g_hasMyPos && m.hasPos) {
            char dbuf[24]{};
            snprintf(dbuf, sizeof(dbuf), " [%.0fm]", sqrt(static_cast<double>(SellerDistSq(m))) / 10.0);
            mLabel += dbuf;
        }
        for (const auto& sl : m.slots) {
            if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
            if (already.count(sl.itemId)) continue;

            std::string displayName = ResolveItemName(sl.itemId);
            if (IsMispricedItemIgnored(sl.itemId, displayName)) continue;

            auto hit = g_histStats.find(sl.itemId);
            if (hit == g_histStats.end()) continue;
            if (hit->second.count < faircfg::kMinSamplesForDeal) continue;

            auto [cit, inserted] = fairCache.emplace(sl.itemId, FairStat{});
            if (inserted) cit->second = ComputeFairStat(hit->second);
            const FairStat& fs = cit->second;
            if (!fs.valid || fs.confidence < faircfg::kMediumConfidence) continue;
            if (sl.price >= fs.fairPrice) continue;

            uint32_t diff = fs.fairPrice - sl.price;
            if (diff < faircfg::kMinDiffNoah) continue;
            double pct = static_cast<double>(diff) * 100.0
                       / static_cast<double>(fs.fairPrice);
            if (pct < faircfg::kMinDiscountPct) continue;

            auto bit = best.find(sl.itemId);
            if (bit == best.end() ||
                pct > bit->second.pct ||
                (pct == bit->second.pct && (sl.price < bit->second.cur ||
                 (sl.price == bit->second.cur && sid < bit->second.sid)))) {
                best[sl.itemId] = Best{ sl.price, fs.fairPrice, diff, sid, pct, mLabel };
            }
        }
    }

    // Deterministik siralama: fark (desc), indirim yuzdesi (desc), itemId (asc)
    std::vector<std::pair<uint32_t, Best>> sorted(best.begin(), best.end());
    std::sort(sorted.begin(), sorted.end(),
        [](const auto& a, const auto& b) {
            if (a.second.diff != b.second.diff) return a.second.diff > b.second.diff;
            if (a.second.pct != b.second.pct) return a.second.pct > b.second.pct;
            return a.first < b.first;
        });

    size_t added = 0;
    for (auto& [itemId, bst] : sorted) {
        if (added >= faircfg::kMaxFairRows) break;

        std::string itemName = ResolveItemName(itemId) + " (Adil)";
        if (!searchLower.empty()) {
            char idBuf[32]{};
            snprintf(idBuf, sizeof(idBuf), "%u", itemId);
            std::string nameLower = itemName;
            for (char& c : nameLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            std::string sellLower = bst.sellerLabel;
            for (char& c : sellLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            if (nameLower.find(searchLower) == std::string::npos &&
                std::string(idBuf).find(searchLower) == std::string::npos &&
                sellLower.find(searchLower) == std::string::npos) {
                continue;
            }
        }

        uint64_t key = (static_cast<uint64_t>(itemId) << 16) | static_cast<uint64_t>(bst.sid);
        activeMisKeys.insert(key);
        auto [fit, inserted] = firstSeenMap.emplace(key, nowTick);
        (void)inserted;
        uint64_t firstSeen = fit->second;

        MispricedRow r;
        r.itemId        = itemId;
        r.itemName      = std::move(itemName);
        r.sellSid       = bst.sid;
        r.sellLabel     = std::move(bst.sellerLabel);
        r.prevPrice     = bst.fair;
        r.curPrice      = bst.cur;
        r.diff          = static_cast<int64_t>(bst.fair) - static_cast<int64_t>(bst.cur);
        r.dropPct       = bst.pct;
        r.firstSeenTick = firstSeen;

        rows.push_back(std::move(r));
        ++added;
    }
}

void RebuildMispricedView() {
    uint32_t prevMisItem = 0;
    uint16_t prevMisSid = 0;
    bool hadMisSel = false;
    if (g_misListView) {
        int sel = ListView_GetNextItem(g_misListView, -1, LVNI_SELECTED);
        if (sel >= 0 && sel < static_cast<int>(g_misRows.size())) {
            prevMisItem = g_misRows[static_cast<size_t>(sel)].itemId;
            prevMisSid = g_misRows[static_cast<size_t>(sel)].sellSid;
            hadMisSel = true;
        }
    }
    wchar_t searchW[128]{};
    GetWindowTextW(g_searchEdit, searchW, 128);
    std::string searchLower = WideToUtf8(searchW);
    for (char& c : searchLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));

    struct CurMin {
        uint32_t price = UINT32_MAX;
        uint16_t sid = 0;
        std::string label;
    };
    std::unordered_map<uint32_t, CurMin> curMins;
    for (const auto& [sid, m] : g_merchants) {
        if (!m.active || !m.scanned || m.isBuying) continue;
        char sidStr[16]{};
        snprintf(sidStr, sizeof(sidStr), "0x%04X", sid);
        std::string label = m.sellerName.empty() ? std::string(sidStr) : (m.sellerName + " (" + sidStr + ")");
        if (g_hasMyPos && m.hasPos) {
            char dbuf[24]{};
            snprintf(dbuf, sizeof(dbuf), " [%.0fm]", sqrt(static_cast<double>(SellerDistSq(m))) / 10.0);
            label += dbuf;
        }
        for (const auto& sl : m.slots) {
            if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
            auto& cm = curMins[sl.itemId];
            if (sl.price < cm.price) {
                cm.price = sl.price;
                cm.sid = sid;
                cm.label = label;
            }
        }
    }

    g_misRows.clear();
    uint64_t nowGlowTick = GetTickCount64();
    std::unordered_set<uint64_t> activeMisKeys;
    if (!g_prevCompare.minSellByItem.empty()) {
        activeMisKeys.reserve(curMins.size());
        for (const auto& [itemId, cm] : curMins) {
            auto pit = g_prevCompare.minSellByItem.find(itemId);
            if (pit == g_prevCompare.minSellByItem.end()) continue;
            uint32_t prevP = pit->second;
            if (prevP <= cm.price) continue;
            if (static_cast<uint64_t>(cm.price) * 100ULL > static_cast<uint64_t>(prevP) * 75ULL) continue;
            if ((prevP - cm.price) < 10000u) continue;

            uint64_t misKey = (static_cast<uint64_t>(itemId) << 16) | static_cast<uint64_t>(cm.sid);
            activeMisKeys.insert(misKey);
            auto [fit, inserted] = g_misFirstSeen.emplace(misKey, nowGlowTick);
            uint64_t firstSeen = fit->second;

            std::string name = ResolveItemName(itemId);
            if (IsMispricedItemIgnored(itemId, name)) continue;
            if (!searchLower.empty()) {
                char idBuf[32]{};
                snprintf(idBuf, sizeof(idBuf), "%u", itemId);
                std::string nameLower = name;
                for (char& c : nameLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                std::string sellLower = cm.label;
                for (char& c : sellLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                if (nameLower.find(searchLower) == std::string::npos &&
                    std::string(idBuf).find(searchLower) == std::string::npos &&
                    sellLower.find(searchLower) == std::string::npos) {
                    continue;
                }
            }

            MispricedRow r;
            r.itemId = itemId;
            r.itemName = std::move(name);
            r.sellSid = cm.sid;
            r.sellLabel = cm.label;
            r.prevPrice = prevP;
            r.curPrice = cm.price;
            r.diff = static_cast<int64_t>(prevP) - static_cast<int64_t>(cm.price);
            r.dropPct = (prevP > 0) ? (static_cast<double>(r.diff) * 100.0 / static_cast<double>(prevP)) : 0.0;
            r.firstSeenTick = firstSeen;
            g_misRows.push_back(std::move(r));
        }
    }
    AppendFairDeals(g_misRows, g_misFirstSeen, activeMisKeys, searchLower, nowGlowTick);
    int64_t bestDiff = 0;
    for (const auto& r : g_misRows) {
        if (r.diff > bestDiff) {
            bestDiff = r.diff;
        }
    }
    for (const auto& r : g_misRows) {
        activeMisKeys.insert((static_cast<uint64_t>(r.itemId) << 16) | static_cast<uint64_t>(r.sellSid));
    }
    for (auto it = g_misFirstSeen.begin(); it != g_misFirstSeen.end(); ) {
        if (!activeMisKeys.count(it->first)) it = g_misFirstSeen.erase(it);
        else ++it;
    }

    std::sort(g_misRows.begin(), g_misRows.end(), [](const MispricedRow& a, const MispricedRow& b) {
        int cmp = 0;
        switch (g_misSortCol) {
        case 0: cmp = _stricmp(a.itemName.c_str(), b.itemName.c_str()); break;
        case 1: cmp = (a.prevPrice < b.prevPrice) ? -1 : (a.prevPrice > b.prevPrice ? 1 : 0); break;
        case 2: cmp = (a.curPrice < b.curPrice) ? -1 : (a.curPrice > b.curPrice ? 1 : 0); break;
        case 3: cmp = (a.diff < b.diff) ? -1 : (a.diff > b.diff ? 1 : 0); break;
        case 4: cmp = (a.dropPct < b.dropPct) ? -1 : (a.dropPct > b.dropPct ? 1 : 0); break;
        case 5: cmp = _stricmp(a.sellLabel.c_str(), b.sellLabel.c_str()); break;
        }
        return g_misSortAsc ? (cmp < 0) : (cmp > 0);
    });
    for (auto& [sid, m] : g_merchants) m.hasOpportunity = false;
    for (const auto& r : g_arbRows) {
        if (r.sellSid != 0) {
            auto mit = g_merchants.find(r.sellSid);
            if (mit != g_merchants.end()) mit->second.hasOpportunity = true;
        }
        if (r.buySid != 0) {
            auto mit = g_merchants.find(r.buySid);
            if (mit != g_merchants.end()) mit->second.hasOpportunity = true;
        }
    }
    for (const auto& r : g_misRows) {
        if (r.sellSid != 0) {
            auto mit = g_merchants.find(r.sellSid);
            if (mit != g_merchants.end()) mit->second.hasOpportunity = true;
        }
    }

    if (g_arbSummaryLbl && g_activeTab == 3) {
        size_t fairCount = 0;
        for (const auto& r : g_misRows) {
            if (IsFairDealRow(r)) ++fairCount;
        }
        size_t snapCount = g_misRows.size() - fairCount;
        wchar_t sbuf[256]{};
        if (g_prevCompare.minSellByItem.empty() && g_misRows.empty()) {
            if (g_snapMeta.lastSlot >= 1 && g_snapMeta.lastSlot <= 2) {
                swprintf_s(sbuf, L"Slot %d kaydedildi (ilk kayit). Yeni tarama sonrasi tekrar 'Kaydet & Karsilastir'a basin.",
                    g_snapMeta.lastSlot);
            } else {
                wcscpy_s(sbuf, L"Kayitli tarama yok · 'Kaydet & Karsilastir' ile taramayi kaydedip karsilastirin.");
            }
        } else if (g_prevCompare.minSellByItem.empty()) {
            uint32_t bestU32 = (bestDiff > 0) ? static_cast<uint32_t>(std::min<int64_t>(bestDiff, UINT32_MAX)) : 0u;
            std::wstring bestW = Utf8ToWide(FormatCommas(bestU32));
            swprintf_s(sbuf, L"Adil Fiyat Firsati: %zu esya (Gecmis verisi, %%25+ indirim)  |  En Buyuk Dusus: %s Noah  |  Cift tik: Saticiya Git",
                fairCount, bestW.c_str());
        } else if (g_misRows.empty()) {
            if (g_prevCompare.slot >= 1) {
                swprintf_s(sbuf, L"Slot %d (%s, %zu esya) ile karsilastirildi: %%25+ ve 10K+ Noah ucuzlayan esya yok.",
                    g_prevCompare.slot, Utf8ToWide(g_prevCompare.savedAt).c_str(), g_prevCompare.minSellByItem.size());
            } else {
                swprintf_s(sbuf, L"Onceki taramaya (%zu esya) gore %%25+ ve 10K+ Noah ucuzlayan yanlis fiyat yok.",
                    g_prevCompare.minSellByItem.size());
            }
        } else {
            uint32_t bestU32 = (bestDiff > 0) ? static_cast<uint32_t>(std::min<int64_t>(bestDiff, UINT32_MAX)) : 0u;
            std::wstring bestW = Utf8ToWide(FormatCommas(bestU32));
            if (g_prevCompare.slot >= 1) {
                swprintf_s(sbuf, L"Slot %d (%s): %zu firsat (%zu snap + %zu adil)  |  En Buyuk Dusus: %s Noah  |  Cift tik: Saticiya Git",
                    g_prevCompare.slot, Utf8ToWide(g_prevCompare.savedAt).c_str(),
                    g_misRows.size(), snapCount, fairCount, bestW.c_str());
            } else {
                swprintf_s(sbuf, L"Yanlis Fiyat: %zu esya (%zu snap + %zu adil)  |  En Buyuk Dusus: %s Noah  |  Cift tik: Saticiya Git",
                    g_misRows.size(), snapCount, fairCount, bestW.c_str());
            }
        }
        SetWindowTextW(g_arbSummaryLbl, sbuf);
    }

    if (g_misListView) {
        ListView_SetItemCountEx(g_misListView, static_cast<int>(g_misRows.size()), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        if (hadMisSel) {
            int oldSel = ListView_GetNextItem(g_misListView, -1, LVNI_SELECTED);
            int newIdx = -1;
            for (size_t i = 0; i < g_misRows.size(); ++i) {
                if (g_misRows[i].itemId == prevMisItem && g_misRows[i].sellSid == prevMisSid) {
                    newIdx = static_cast<int>(i);
                    break;
                }
            }
            if (newIdx != oldSel) {
                if (oldSel >= 0) ListView_SetItemState(g_misListView, oldSel, 0, LVIS_SELECTED | LVIS_FOCUSED);
                if (newIdx >= 0) ListView_SetItemState(g_misListView, newIdx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            }
            if (newIdx < 0 && g_activeTab >= 3) {
                g_selSellSid = 0;
                g_selBuySid = 0;
            }
        }
        InvalidateRect(g_misListView, nullptr, FALSE);
    }
    UpdateStatusBar();
}

void LoadYawRateCalib() {
    if (!g_yawRatePath[0]) return;
    std::string raw;
    if (!ReadTextFileBounded(g_yawRatePath, raw) || raw.empty()) return;
    char* endp = nullptr;
    double v = strtod(raw.c_str(), &endp);
    if (endp == raw.c_str() || v < 0.50 || v > 5.50) return;
    g_walkYawRate = v;
}

void SaveYawRateCalib() {
    if (!g_yawRatePath[0]) return;
    char buf[32]{};
    snprintf(buf, sizeof(buf), "%.4f\n", g_walkYawRate);
    WriteTextFileAtomic(g_yawRatePath, buf);
}

bool IsProcessElevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION elev{};
    DWORD sz = sizeof(elev);
    bool res = GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &sz) && elev.TokenIsElevated != 0;
    CloseHandle(tok);
    return res;
}

void LoadWatchlistFile(const wchar_t* path) {
    g_watchlist.clear();
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        // Create helpful template once
        HANDLE hw = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hw != INVALID_HANDLE_VALUE) {
            const char* tpl = "# KO4FUN Sniper Alarm Listesi (ItemID=MaxFiyatNoah)\r\n# Ornek: 379021000=2500000\r\n";
            DWORD w = 0;
            WriteFile(hw, tpl, static_cast<DWORD>(strlen(tpl)), &w, nullptr);
            CloseHandle(hw);
        }
        return;
    }
    DWORD sz = GetFileSize(h, nullptr);
    if (sz > 0 && sz < 1024 * 1024) {
        std::string buf(sz, '\0');
        DWORD r = 0;
        if (ReadFile(h, buf.data(), sz, &r, nullptr) && r > 0) {
            size_t pos = 0;
            if (r >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF &&
                static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) {
                pos = 3;
            }
            while (pos < r) {
                size_t nl = buf.find('\n', pos);
                if (nl == std::string::npos) nl = r;
                std::string line = buf.substr(pos, nl - pos);
                pos = nl + 1;
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
                if (line.empty() || line[0] == '#' || line[0] == ';') continue;
                size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string sId = line.substr(0, eq);
                std::string sPr = line.substr(eq + 1);
                while (!sId.empty() && (sId.front() == ' ' || sId.front() == '\t')) sId.erase(sId.begin());
                while (!sPr.empty() && (sPr.front() == ' ' || sPr.front() == '\t')) sPr.erase(sPr.begin());
                if (sId.empty() || sPr.empty() || sId[0] == '-' || sPr[0] == '-') continue;
                errno = 0; char* e1 = nullptr;
                unsigned long idVal = strtoul(sId.c_str(), &e1, 10);
                if (errno == ERANGE || e1 == sId.c_str() || idVal > UINT32_MAX) continue;
                errno = 0; char* e2 = nullptr;
                unsigned long prVal = strtoul(sPr.c_str(), &e2, 10);
                if (errno == ERANGE || e2 == sPr.c_str() || prVal > UINT32_MAX) continue;
                uint32_t id = static_cast<uint32_t>(idVal);
                uint32_t maxP = static_cast<uint32_t>(prVal);
                if (id != 0 && maxP > 0) g_watchlist[id] = maxP;
            }
        }
    }
    CloseHandle(h);
}

void CheckMerchantAlerts(MerchantRecord& m) {
    if (!m.scanned || m.isBuying) return;
    bool hit = false;
    for (const auto& sl : m.slots) {
        if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
        auto wit = g_watchlist.find(sl.itemId);
        if (wit != g_watchlist.end() && sl.price <= wit->second) {
            hit = true;
            break;
        }
        auto hitStat = g_histStats.find(sl.itemId);
        if (hitStat != g_histStats.end() && hitStat->second.count >= 3) {
            uint32_t med = hitStat->second.Median();
            if (med > sl.price &&
                static_cast<uint64_t>(sl.price) * 100ULL <= static_cast<uint64_t>(med) * 60ULL &&
                (med - sl.price) >= 10000u) {
                hit = true;
                break;
            }
        }
    }
    if (hit && !m.hasAlert) {
        m.hasAlert = true;
        if (g_soundAlert) {
            MessageBeep(MB_ICONASTERISK);
            if (g_hwnd && GetForegroundWindow() != g_hwnd) {
                FLASHWINFO fw{ sizeof(fw), g_hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0 };
                FlashWindowEx(&fw);
            }
        }
    }
}

bool SendScanKey(WORD vk, WORD scan, bool down) {
    (void)vk;
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = 0;
    in.ki.wScan = scan;
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    return SendInput(1, &in, sizeof(INPUT)) == 1;
}

void SetWalkKey(bool& flag, WORD vk, WORD scan, bool down) {
    if (flag == down) return;
    bool sent = SendScanKey(vk, scan, down);
    if (!down && g_gameHwnd && IsWindow(g_gameHwnd) && GetForegroundWindow() != g_gameHwnd) {
        PostMessageW(g_gameHwnd, WM_KEYUP, vk, 0xC0000001 | (static_cast<LPARAM>(scan) << 16));
    }
    if (sent || !down) flag = down;
}

void ReleaseAllWalkKeys(bool forceKeyUp = false) {
    const bool anyHeld = (g_keyWDown || g_keySDown || g_keyADown || g_keyDDown);
    HWND gw = (g_gameHwnd && IsWindow(g_gameHwnd)) ? g_gameHwnd : nullptr;
    const bool gameFocused = (gw && GetForegroundWindow() == gw);
    if ((anyHeld || forceKeyUp) && !gameFocused) {
        g_pendingFocusReturnKeyUp = true;
    }
    if (forceKeyUp) {
        struct WalkKeyDesc { WORD vk; WORD scan; };
        static constexpr WalkKeyDesc kWalkKeys[4] = {
            { 'W', 0x11 }, { 'S', 0x1F }, { 'A', 0x1E }, { 'D', 0x20 }
        };
        for (const auto& k : kWalkKeys) {
            SendScanKey(k.vk, k.scan, false);
            if (gw && !gameFocused) {
                PostMessageW(gw, WM_KEYUP, k.vk, 0xC0000001 | (static_cast<LPARAM>(k.scan) << 16));
            }
        }
        g_keyWDown = false;
        g_keySDown = false;
        g_keyADown = false;
        g_keyDDown = false;
        return;
    }
    SetWalkKey(g_keyWDown, 'W', 0x11, false);
    SetWalkKey(g_keySDown, 'S', 0x1F, false);
    SetWalkKey(g_keyADown, 'A', 0x1E, false);
    SetWalkKey(g_keyDDown, 'D', 0x20, false);
}

HWND FindGameWindow() {
    if (g_gameHwnd && IsWindow(g_gameHwnd) && IsWindowVisible(g_gameHwnd)) {
        return g_gameHwnd;
    }
    g_gameHwnd = nullptr;
    static uint64_t s_lastEnumFailTick = 0;
    uint64_t nowEnum = GetTickCount64();
    if (s_lastEnumFailTick != 0 && (nowEnum - s_lastEnumFailTick < 750ULL)) {
        return nullptr;
    }
    s_lastEnumFailTick = nowEnum;
    struct FindCtx { HWND self; HWND found; int64_t bestArea; bool exeOnly; } ctx{ g_hwnd, nullptr, 0, true };
    auto enumProc = [](HWND hw, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<FindCtx*>(lp);
        if (hw == c->self || !IsWindowVisible(hw)) return TRUE;
        if (GetWindow(hw, GW_OWNER) != nullptr) return TRUE;
        RECT cr{};
        if (!GetClientRect(hw, &cr) || (cr.right - cr.left) < 320 || (cr.bottom - cr.top) < 240) return TRUE;
        int64_t area = static_cast<int64_t>(cr.right - cr.left) * static_cast<int64_t>(cr.bottom - cr.top);
        if (area <= c->bestArea) return TRUE;
        if (c->exeOnly) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hw, &pid);
            if (pid != 0) {
                HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                if (hp) {
                    wchar_t exe[MAX_PATH]{};
                    DWORD sz = MAX_PATH;
                    if (QueryFullProcessImageNameW(hp, 0, exe, &sz)) {
                        std::wstring ex(exe);
                        for (wchar_t& ch : ex) ch = static_cast<wchar_t>(towlower(ch));
                        if (ex.find(L"warfare_x64.exe") != std::wstring::npos ||
                            ex.find(L"warfare.exe") != std::wstring::npos ||
                            ex.find(L"knightonline.exe") != std::wstring::npos ||
                            ex.find(L"ko4fun.exe") != std::wstring::npos) {
                            c->found = hw;
                            c->bestArea = area;
                        }
                    }
                    CloseHandle(hp);
                }
            }
            return TRUE;
        }
        wchar_t title[128]{};
        GetWindowTextW(hw, title, 128);
        std::wstring tl(title);
        for (wchar_t& ch : tl) ch = static_cast<wchar_t>(towlower(ch));
        if ((tl.find(L"knight") != std::wstring::npos || tl.find(L"ko4fun") != std::wstring::npos || tl.find(L"warfare") != std::wstring::npos) &&
            tl.find(L"pazar") == std::wstring::npos && tl.find(L"nativepackets") == std::wstring::npos) {
            c->found = hw;
            c->bestArea = area;
        }
        return TRUE;
    };
    EnumWindows(enumProc, reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.found) {
        ctx.exeOnly = false;
        EnumWindows(enumProc, reinterpret_cast<LPARAM>(&ctx));
    }
    g_gameHwnd = ctx.found;
    return g_gameHwnd;
}

bool FocusGameWindow() {
    HWND gw = FindGameWindow();
    if (!gw) return false;
    if (IsIconic(gw)) ShowWindow(gw, SW_RESTORE);
    SetForegroundWindow(gw);
    return true;
}

void StopWalking() {
    const uint64_t nowStop = GetTickCount64();
    const bool wasMovingForStop = (g_keyWDown || g_walkLast06Moving);
    ReleaseAllWalkKeys(g_walking || g_keyWDown || g_keySDown || g_keyADown || g_keyDDown);
    if (wasMovingForStop) {
        g_lastWalkStopTick = nowStop;
        g_walkStopSettleUntilTick = nowStop + 90ULL;
    }
    g_walking = false;
    SyncEstPosToMyPos(nowStop);
    g_walkSid = 0;
    g_navSid = 0;
    g_walkStuckCount = 0;
    g_walkRecoveryStage = 0;
    g_walkSkipCount = 0;
    g_walkRecoverySubPhase = 0;
    g_walkRecoveryUntilTick = 0;
    g_walkBestDist = 1e9;
    g_walkSteerState = WalkSteerState::AcquireHeading;
    if (g_tourPhase == TourPhase::Off) {
        g_walkHeadingValid = false;
        g_walkEstSpeed = 90.0;
    }
    if (g_diagEnabled) {
        if (g_diagRecActive) {
            LogDiagRecoveryExit(GetTickCount64(), g_walkRouteId, g_walkPathIdx, g_walkRecoverySubPhase, "timeout", g_myX, g_myZ);
        }
        ResetDiagWallNearTracker();
    }
    g_walkLast06Moving = false;
    g_walkHasSample = false;
    g_walkPendingCalib = false;
    g_walkTurnWithW = false;
    g_walkTurnErrSign = 1.0;
    g_walkPrevErr = 0.0;
    g_walkTurnEndTick = 0;
    g_turnUntilTick = 0;
    g_walkWStartTick = 0;
    g_walkPulsePauseUntil = 0;
    g_walkPostTurnCooldownUntil = 0;
    g_walkWait06AfterTurn = false;
    g_walkGot06AfterTurn = false;
    g_walkStuckFrozen = false;
    g_walkCrossedWaypoint = false;
    g_walkCrossedRouteId = 0;
    g_walkHasPrevReal06 = false;
    g_walkPrevReal06RouteId = 0;
    g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
    g_walkTurnsSinceProgress = 0;
    g_walkLastProgressCheckTick = 0;
    g_walkApproachTapCooldownUntil = 0;
    g_walkPrevMyX = 0;
    g_walkPrevMyZ = 0;
    g_walkPath.clear();
    g_walkPathIdx = 0;
    g_oppGoalX = 0;
    g_oppGoalZ = 0;
    g_oppFinalReplanCount = 0;
    g_oppLastFinalReplanTick = 0;
    g_lastDiagPassedNodeIdx = static_cast<size_t>(-1);
    if (g_btnWalk) SetWindowTextW(g_btnWalk, L"Saticiya Git");
    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
}

void StopTour() {
    const bool wasActive = (g_tourActive || g_walking || g_tourPhase != TourPhase::Off);
    g_tourPhase = TourPhase::Off;
    g_tourActive = false;
    g_tourSnapCount = 0;
    g_tourSnapBackoffUntilTick = 0;
    g_tourBubbleDoneTick = 0;
    g_tourStartIdx = 0;
    g_tourDir = 1;
    g_tourPauseMidLeg = false;
    g_tourDynDetours.clear();
    g_tourDetourIdx = 0;
    g_tourInDetour = false;
    g_tourDetoursVisitedLap = 0;
    g_consecTimeouts = 0;
    g_scanBackoffUntilTick = 0;
    g_pendingUserOpenSid = 0;
    g_pendingUserOpenStage = PendingUserOpenStage::None;
    g_pendingUserOpenWaitClose = false;
    g_pendingUserOpenCloseOp = 0;
    g_pendingUserOpenCloseRetrySent = false;
    g_pendingUserOpenStartTick = 0;
    g_userOpenSid = 0;
    g_userOpenInFlightBuy = false;
    g_userOpenRetryCount = 0;
    g_userOpenTriedAlt = false;
    g_userOpenPostStopPending = false;
    g_userOpenSentTick = 0;
    if (g_btnTour) SetWindowTextW(g_btnTour, L"Oto-Tur");
    StopWalking();
    if (wasActive) ReleaseAllWalkKeys(true);
}

bool IsTourClosedLoop(const std::vector<Waypoint>& pts) {
    if (pts.size() <= 2) return true;
    double dx = static_cast<double>(pts.back().x) - static_cast<double>(pts.front().x);
    double dz = static_cast<double>(pts.back().z) - static_cast<double>(pts.front().z);
    return hypot(dx, dz) <= 80.0;
}

size_t PeekNextTourStep(size_t curIdx, int dir, size_t count, bool closedLoop) {
    if (count <= 1) return 0;
    if (closedLoop) return (curIdx + 1) % count;
    if (dir >= 0) {
        if (curIdx + 1 < count) return curIdx + 1;
        return curIdx - 1;
    }
    if (curIdx > 0) return curIdx - 1;
    return 1;
}

size_t NextTourStep(size_t curIdx, int& dir, size_t count, bool closedLoop, bool& wrappedCycle) {
    wrappedCycle = false;
    if (count <= 1) {
        wrappedCycle = true;
        dir = 1;
        return 0;
    }
    if (closedLoop) {
        dir = 1;
        size_t nxt = (curIdx + 1) % count;
        wrappedCycle = (nxt == 0);
        return nxt;
    }
    if (dir >= 0) {
        if (curIdx + 1 < count) return curIdx + 1;
        dir = -1;
        return curIdx - 1;
    }
    if (curIdx > 0) return curIdx - 1;
    dir = 1;
    wrappedCycle = true;
    return 1;
}

bool IsTourTurnaroundEndpoint(size_t curIdx, int dir, size_t count, bool closedLoop) {
    if (count <= 1) return true;
    if (closedLoop) return false;
    return (dir >= 0 && curIdx + 1 >= count) || (dir < 0 && curIdx == 0);
}

bool ProcessTourRecordSample(std::vector<Waypoint>& pts, bool& hasHeading, double& lastHeading,
                             bool& hasPrev, uint16_t& prevX, uint16_t& prevZ,
                             uint16_t curX, uint16_t curZ) {
    if (pts.empty()) {
        pts.push_back({ curX, curZ });
        hasHeading = false;
        hasPrev = true;
        prevX = curX;
        prevZ = curZ;
        return true;
    }
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    if (!hasPrev) {
        hasPrev = true;
        prevX = pts.back().x;
        prevZ = pts.back().z;
    }
    double stepDx = static_cast<double>(curX) - static_cast<double>(prevX);
    double stepDz = static_cast<double>(curZ) - static_cast<double>(prevZ);
    double stepDist = hypot(stepDx, stepDz);
    if (stepDist < 12.0) return false;

    double distFromLastPt = hypot(static_cast<double>(curX) - static_cast<double>(pts.back().x),
                                  static_cast<double>(curZ) - static_cast<double>(pts.back().z));
    double stepHeading = atan2(stepDx, stepDz);

    if (!hasHeading) {
        lastHeading = stepHeading;
        hasHeading = true;
        prevX = curX;
        prevZ = curZ;
        if (distFromLastPt >= 95.0) {
            pts.push_back({ curX, curZ });
            return true;
        }
        return false;
    }

    double dHead = fabs(WrapPi(stepHeading - lastHeading));
    bool added = false;
    if (dHead >= 18.0 * kDegToRad) {
        // Corner detected: record the actual corner vertex (prev) before turning;
        // if prev was already recorded (or <20u from pts.back()), record cur as the new leg direction.
        double prevFromLast = hypot(static_cast<double>(prevX) - static_cast<double>(pts.back().x),
                                    static_cast<double>(prevZ) - static_cast<double>(pts.back().z));
        if (prevFromLast >= 20.0) {
            pts.push_back({ prevX, prevZ });
            added = true;
            double curFromLast = hypot(static_cast<double>(curX) - static_cast<double>(pts.back().x),
                                       static_cast<double>(curZ) - static_cast<double>(pts.back().z));
            if (curFromLast >= 95.0) {
                pts.push_back({ curX, curZ });
            }
        } else if (distFromLastPt >= 20.0) {
            pts.push_back({ curX, curZ });
            added = true;
        }
        lastHeading = stepHeading;
    } else if (distFromLastPt >= 95.0) {
        pts.push_back({ curX, curZ });
        lastHeading = stepHeading;
        added = true;
    } else if (distFromLastPt >= 20.0) {
        lastHeading = atan2(static_cast<double>(curX) - static_cast<double>(pts.back().x),
                            static_cast<double>(curZ) - static_cast<double>(pts.back().z));
    }

    prevX = curX;
    prevZ = curZ;
    return added;
}

void ComputePurePursuitTarget(const std::vector<Waypoint>& pts, size_t curIdx, int dir, bool closedLoop,
                              double myX, double myZ, double lookaheadDist, double& outX, double& outZ) {
    if (pts.empty()) { outX = myX; outZ = myZ; return; }
    if (curIdx >= pts.size()) curIdx = 0;
    outX = static_cast<double>(pts[curIdx].x);
    outZ = static_cast<double>(pts[curIdx].z);
    if (pts.size() == 1 || IsTourTurnaroundEndpoint(curIdx, dir, pts.size(), closedLoop)) return;

    // Corner-aware guard: never cut sharp corners (>28 deg) into stalls/walls
    size_t nxtIdx = PeekNextTourStep(curIdx, dir, pts.size(), closedLoop);
    if (nxtIdx != curIdx) {
        double inX = outX - myX;
        double inZ = outZ - myZ;
        double segX = static_cast<double>(pts[nxtIdx].x) - outX;
        double segZ = static_cast<double>(pts[nxtIdx].z) - outZ;
        if (hypot(inX, inZ) > 5.0 && hypot(segX, segZ) > 5.0) {
            double turnAng = fabs(WrapPi(atan2(segX, segZ) - atan2(inX, inZ)));
            if (turnAng > 0.49) return; // > ~28 deg: aim straight at curIdx until reached
        }
    }

    double distToCur = hypot(outX - myX, outZ - myZ);
    if (distToCur >= lookaheadDist) return;

    double rem = lookaheadDist - distToCur;
    size_t idx = curIdx;
    int simDir = dir;
    for (size_t step = 0; step < pts.size() && rem > 0.0; ++step) {
        if (IsTourTurnaroundEndpoint(idx, simDir, pts.size(), closedLoop)) {
            outX = static_cast<double>(pts[idx].x);
            outZ = static_cast<double>(pts[idx].z);
            return;
        }
        bool dummyWrap = false;
        size_t nxt = NextTourStep(idx, simDir, pts.size(), closedLoop, dummyWrap);
        double ax = static_cast<double>(pts[idx].x);
        double az = static_cast<double>(pts[idx].z);
        double bx = static_cast<double>(pts[nxt].x);
        double bz = static_cast<double>(pts[nxt].z);
        double segLen = hypot(bx - ax, bz - az);
        if (segLen >= rem && segLen > 1e-6) {
            double t = rem / segLen;
            outX = ax + (bx - ax) * t;
            outZ = az + (bz - az) * t;
            return;
        }
        rem -= segLen;
        idx = nxt;
        outX = bx;
        outZ = bz;
    }
}

size_t CountInRangeQueuedMerchants() {
    size_t cnt = 0;
    for (uint16_t sid : g_scanQueue) {
        auto it = g_merchants.find(sid);
        if (it == g_merchants.end()) continue;
        const auto& m = it->second;
        if (!m.active || m.scanned || m.busySkip || m.busyTemp) continue;
        if (m.isBuying && !g_scanBuy) continue;
        if (g_hasMyPos && m.hasPos && SellerDistSq(m) > g_maxScanDistSq) continue;
        ++cnt;
    }
    return cnt;
}

bool HasUnscannedMerchantInStopRange(uint32_t rangeSq, uint64_t now) {
    for (const auto& [sid, m] : g_merchants) {
        (void)sid;
        if (!m.active || m.scanned || m.busySkip) continue;
        if (m.busyStreak >= 3 && m.lastBusyTick != 0 && (now - m.lastBusyTick < 180000ULL)) continue;
        if (m.isBuying && !g_scanBuy) continue;
        if (m.busyTemp && (now - m.lastFailTick < 10000ULL)) continue;
        if (m.failCount >= 3) {
            const uint32_t shift = std::min<uint32_t>(m.failCount - 3u, 4u);
            const uint64_t backoffMs = std::min<uint64_t>(300000ULL, 20000ULL << shift);
            if (now - m.lastFailTick < backoffMs) continue;
            if (!HasMovedSinceFail(m) && (now - m.lastFailTick < 180000ULL)) continue;
        }
        if (m.failed && ((now - m.lastFailTick < 5000ULL) || !HasMovedSinceFail(m))) continue;
        if (g_hasMyPos && (!m.hasPos || SellerDistSq(m) > rangeSq)) continue;
        return true;
    }
    return false;
}

std::vector<Waypoint> CollectUncoveredTourTargets() {
    std::vector<Waypoint> out;
    uint64_t now = GetTickCount64();
    for (const auto& [sid, m] : g_merchants) {
        (void)sid;
        if (!m.active || !m.hasPos || m.scanned || m.busySkip) continue;
        if (m.busyStreak >= 3 && m.lastBusyTick != 0 && (now - m.lastBusyTick < 180000ULL)) continue;
        if (m.isBuying && !g_scanBuy) continue;
        if (m.failCount >= 3) continue;
        out.push_back({ m.posX, m.posZ });
    }
    return out;
}

void BuildDynamicCoverRoute(const std::vector<Waypoint>& rawTargets, uint16_t startX, uint16_t startZ,
                            const MoradonNavMap* navMap, uint32_t coverRadiusRaw,
                            std::vector<Waypoint>& outStops) {
    outStops.clear();
    if (rawTargets.empty()) return;

    std::vector<Waypoint> targets;
    if (rawTargets.size() > 300) {
        std::unordered_set<uint32_t> cellSeen;
        targets.reserve(rawTargets.size());
        for (const auto& t : rawTargets) {
            uint32_t key = (static_cast<uint32_t>(t.x / 15u) << 16) | static_cast<uint32_t>(t.z / 15u);
            if (cellSeen.insert(key).second) targets.push_back(t);
        }
    } else {
        targets = rawTargets;
    }

    const int64_t rCover = static_cast<int64_t>(coverRadiusRaw);
    const int64_t rVerify = static_cast<int64_t>(std::max(coverRadiusRaw, kDynCoverMaxVerifyRaw));
    const int64_t rCoverSq = rCover * rCover;
    const int64_t rVerifySq = rVerify * rVerify;
    const int64_t pairMaxSq = (2 * rCover) * (2 * rCover);

    auto distSqWp = [](uint16_t ax, uint16_t az, uint16_t bx, uint16_t bz) -> int64_t {
        int64_t dx = static_cast<int64_t>(ax) - static_cast<int64_t>(bx);
        int64_t dz = static_cast<int64_t>(az) - static_cast<int64_t>(bz);
        return dx * dx + dz * dz;
    };

    std::vector<Waypoint> cands;
    cands.reserve(targets.size() * 2);
    std::unordered_set<uint32_t> candCells;

    auto addUniqueCand = [&](uint16_t x, uint16_t z) {
        uint32_t key = (static_cast<uint32_t>(x / 15u) << 16) | static_cast<uint32_t>(z / 15u);
        if (candCells.insert(key).second) {
            cands.push_back({ x, z });
        }
    };

    auto snapToGreen = [&](Waypoint w) -> Waypoint {
        if (!navMap || !navMap->loaded) return w;
        int r = 0, c = 0;
        MoradonNavMap::WorldToGrid(w.x, w.z, r, c);
        auto gp = navMap->NearestGreenPoint(r, c);
        uint16_t gx = w.x, gz = w.z;
        MoradonNavMap::GridToWorld(gp.first, gp.second, gx, gz);
        return { gx, gz };
    };

    for (const auto& t : targets) {
        Waypoint snapped = snapToGreen(t);
        if (distSqWp(snapped.x, snapped.z, t.x, t.z) <= rVerifySq) {
            addUniqueCand(snapped.x, snapped.z);
        } else {
            addUniqueCand(t.x, t.z);
        }
    }

    const size_t maxPairTargets = std::min<size_t>(targets.size(), 160);
    for (size_t i = 0; i < maxPairTargets; ++i) {
        for (size_t j = i + 1; j < maxPairTargets; ++j) {
            int64_t pd2 = distSqWp(targets[i].x, targets[i].z, targets[j].x, targets[j].z);
            if (pd2 <= pairMaxSq && pd2 >= 40 * 40) {
                uint16_t mx = static_cast<uint16_t>((static_cast<uint32_t>(targets[i].x) + static_cast<uint32_t>(targets[j].x)) / 2u);
                uint16_t mz = static_cast<uint16_t>((static_cast<uint32_t>(targets[i].z) + static_cast<uint32_t>(targets[j].z)) / 2u);
                Waypoint snapped = snapToGreen({ mx, mz });
                if (distSqWp(snapped.x, snapped.z, targets[i].x, targets[i].z) <= rVerifySq &&
                    distSqWp(snapped.x, snapped.z, targets[j].x, targets[j].z) <= rVerifySq) {
                    addUniqueCand(snapped.x, snapped.z);
                }
            }
        }
    }

    std::vector<bool> covered(targets.size(), false);
    size_t remaining = targets.size();
    std::vector<Waypoint> selected;

    while (remaining > 0) {
        size_t bestCand = SIZE_MAX;
        size_t bestCov = 0;
        int64_t bestSumDistSq = INT64_MAX;
        for (size_t ci = 0; ci < cands.size(); ++ci) {
            size_t cov = 0;
            int64_t sumD2 = 0;
            for (size_t ti = 0; ti < targets.size(); ++ti) {
                if (covered[ti]) continue;
                int64_t d2 = distSqWp(cands[ci].x, cands[ci].z, targets[ti].x, targets[ti].z);
                if (d2 <= rCoverSq) {
                    ++cov;
                    sumD2 += d2;
                }
            }
            if (cov > bestCov || (cov == bestCov && cov > 0 && sumD2 < bestSumDistSq)) {
                bestCov = cov;
                bestCand = ci;
                bestSumDistSq = sumD2;
            }
        }
        if (bestCand == SIZE_MAX || bestCov == 0) {
            for (size_t ti = 0; ti < targets.size(); ++ti) {
                if (!covered[ti]) {
                    Waypoint fb = snapToGreen(targets[ti]);
                    if (distSqWp(fb.x, fb.z, targets[ti].x, targets[ti].z) > rVerifySq) {
                        fb = targets[ti];
                    }
                    selected.push_back(fb);
                    for (size_t tj = 0; tj < targets.size(); ++tj) {
                        if (!covered[tj] && distSqWp(fb.x, fb.z, targets[tj].x, targets[tj].z) <= rVerifySq) {
                            covered[tj] = true;
                            --remaining;
                        }
                    }
                    break;
                }
            }
        } else {
            Waypoint chosen = cands[bestCand];
            selected.push_back(chosen);
            for (size_t ti = 0; ti < targets.size(); ++ti) {
                if (!covered[ti] && distSqWp(chosen.x, chosen.z, targets[ti].x, targets[ti].z) <= rCoverSq) {
                    covered[ti] = true;
                    --remaining;
                }
            }
        }
    }

    if (selected.size() <= 1) {
        outStops = std::move(selected);
        return;
    }

    std::vector<bool> used(selected.size(), false);
    outStops.reserve(selected.size());
    double curX = static_cast<double>(startX);
    double curZ = static_cast<double>(startZ);
    for (size_t step = 0; step < selected.size(); ++step) {
        size_t bestI = 0;
        double bestD = 1e18;
        for (size_t i = 0; i < selected.size(); ++i) {
            if (used[i]) continue;
            double d = hypot(static_cast<double>(selected[i].x) - curX,
                             static_cast<double>(selected[i].z) - curZ);
            if (d < bestD) {
                bestD = d;
                bestI = i;
            }
        }
        used[bestI] = true;
        outStops.push_back(selected[bestI]);
        curX = static_cast<double>(selected[bestI].x);
        curZ = static_cast<double>(selected[bestI].z);
    }

    if (outStops.size() >= 3) {
        auto distPt = [](double ax, double az, const Waypoint& b) -> double {
            return hypot(static_cast<double>(b.x) - ax, static_cast<double>(b.z) - az);
        };
        auto distWp = [](const Waypoint& a, const Waypoint& b) -> double {
            return hypot(static_cast<double>(b.x) - static_cast<double>(a.x),
                         static_cast<double>(b.z) - static_cast<double>(a.z));
        };
        for (int pass = 0; pass < 64; ++pass) {
            bool improved = false;
            for (size_t i = 0; i + 1 < outStops.size(); ++i) {
                double px = (i == 0) ? static_cast<double>(startX) : static_cast<double>(outStops[i - 1].x);
                double pz = (i == 0) ? static_cast<double>(startZ) : static_cast<double>(outStops[i - 1].z);
                for (size_t j = i + 1; j < outStops.size(); ++j) {
                    double before = distPt(px, pz, outStops[i]);
                    double after = distPt(px, pz, outStops[j]);
                    if (j + 1 < outStops.size()) {
                        before += distWp(outStops[j], outStops[j + 1]);
                        after += distWp(outStops[i], outStops[j + 1]);
                    }
                    if (after < before - 1e-3) {
                        std::reverse(outStops.begin() + static_cast<ptrdiff_t>(i),
                                     outStops.begin() + static_cast<ptrdiff_t>(j + 1));
                        improved = true;
                    }
                }
            }
            if (!improved) break;
        }
    }
}

void EmitTourLapSummary(uint64_t now, size_t detourCount, std::wstring& outSummary) {
    ++g_tourLapCount;
    size_t lapScanned = 0, lapBusy = 0, lapFailed = 0, lapNoPos = 0, lapGrey = 0;
    for (const auto& [msid, mm] : g_merchants) {
        (void)msid;
        if (!mm.active) continue;
        if (!mm.hasPos) ++lapNoPos;
        if (mm.scanned) ++lapScanned;
        else if (mm.busySkip || mm.busyTemp) ++lapBusy;
        else if (mm.failed && mm.failCount >= 3) ++lapFailed;
        else if (mm.hasPos && (!mm.isBuying || g_scanBuy)) ++lapGrey;
    }
    uint64_t elapsedSec = (g_tourLapStartTick != 0 && now >= g_tourLapStartTick) ? ((now - g_tourLapStartTick) / 1000ULL) : 0ULL;
    g_tourLapStartTick = now;
    wchar_t sbuf[256]{};
    swprintf_s(sbuf, L"Tur %u bitti: taranan %zu, mesgul %zu, basarisiz %zu, konumsuz %zu, sure %llu:%02llu | sapma %zu, gri %zu",
        g_tourLapCount, lapScanned, lapBusy, lapFailed, lapNoPos, elapsedSec / 60ULL, elapsedSec % 60ULL,
        detourCount, lapGrey);
    outSummary = sbuf;
    g_tourDetoursVisitedLap = 0;
}

void FinishTourLapReset() {
    if (g_prevCompare.source != PrevCompareSource::SnapshotSave) {
        SnapshotCurrentScanToPrev();
    }
    RebuildMispricedView();
    RebuildArbitrageView();
    for (auto& [msid, mm] : g_merchants) {
        if (mm.active && !mm.scanned) {
            mm.failed = false;
            mm.failX = 0;
            mm.failZ = 0;
            mm.hasFailPos = false;
            mm.busySkip = false;
            mm.busyTemp = false;
            mm.triedAltSide = false;
            mm.failCount = 0;
            mm.busyCount = 0;
        }
    }
}

void CompleteTourLapWrap(uint64_t now, size_t detourCount, std::wstring& outSummary, bool deferReset = false) {
    EmitTourLapSummary(now, detourCount, outSummary);
    if (!deferReset) {
        FinishTourLapReset();
    }
}

bool SaveTourPoints() {
    if (g_tourPointsPath[0] == L'\0') return false;
    std::string out = "{\n  \"version\": 1,\n  \"points\": [\n";
    for (size_t i = 0; i < g_userTourPoints.size(); ++i) {
        char buf[64]{};
        snprintf(buf, sizeof(buf), "    {\"x\": %u, \"z\": %u}%s\n",
            g_userTourPoints[i].x, g_userTourPoints[i].z,
            (i + 1 < g_userTourPoints.size()) ? "," : "");
        out += buf;
    }
    out += "  ]\n}\n";
    return WriteTextFileAtomic(g_tourPointsPath, out);
}

void LoadTourPoints() {
    g_userTourPoints.clear();
    if (g_tourPointsPath[0] == L'\0') return;
    std::string raw;
    if (!ReadTextFileBounded(g_tourPointsPath, raw)) return;
    size_t bomPos = 0;
    if (raw.size() >= 3 && static_cast<uint8_t>(raw[0]) == 0xEF &&
        static_cast<uint8_t>(raw[1]) == 0xBB && static_cast<uint8_t>(raw[2]) == 0xBF) {
        bomPos = 3;
    }
    JsonCursor jc{ raw, bomPos };
    if (!jc.Consume('{') || jc.Consume('}')) return;
    while (true) {
        std::string key;
        if (!jc.ParseString(key) || !jc.Consume(':')) return;
        if (key == "points") {
            if (!jc.Consume('[')) return;
            if (!jc.Consume(']')) {
                while (true) {
                    if (!jc.Consume('{')) return;
                    uint32_t x = 0, z = 0;
                    bool hasX = false, hasZ = false;
                    if (!jc.Consume('}')) {
                        while (true) {
                            std::string pk;
                            if (!jc.ParseString(pk) || !jc.Consume(':')) return;
                            if (pk == "x") { if (!jc.ParseUInt32(x)) return; hasX = true; }
                            else if (pk == "z") { if (!jc.ParseUInt32(z)) return; hasZ = true; }
                            else { if (!jc.SkipValue()) return; }
                            if (jc.Consume(',')) continue;
                            if (!jc.Consume('}')) return;
                            break;
                        }
                    }
                    if (hasX && hasZ && x <= 65535u && z <= 65535u) {
                        g_userTourPoints.push_back({ static_cast<uint16_t>(x), static_cast<uint16_t>(z) });
                    }
                    if (jc.Consume(',')) continue;
                    if (!jc.Consume(']')) return;
                    break;
                }
            }
        } else {
            if (!jc.SkipValue()) return;
        }
        if (jc.Consume(',')) continue;
        jc.Consume('}');
        break;
    }
}

void AddUserTourPoint(uint16_t x, uint16_t z) {
    g_userTourPoints.push_back({ x, z });
    SaveTourPoints();
    if (g_radarInfoLbl) {
        wchar_t msg[160]{};
        swprintf_s(msg, L"Tur noktasi #%zu eklendi (%u, %u) | Toplam: %zu",
            g_userTourPoints.size(), x, z, g_userTourPoints.size());
        SetWindowTextW(g_radarInfoLbl, msg);
    }
    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
}

void RemoveUserTourPoint(size_t idx) {
    if (idx >= g_userTourPoints.size()) return;
    g_userTourPoints.erase(g_userTourPoints.begin() + static_cast<ptrdiff_t>(idx));
    SaveTourPoints();
    if (g_tourPhase != TourPhase::Off) {
        if (g_userTourPoints.empty()) {
            StopTour();
        } else {
            if (idx < g_tourStartIdx) {
                g_tourStartIdx--;
            } else if (g_tourStartIdx >= g_userTourPoints.size()) {
                g_tourStartIdx = 0;
            }
            if (idx < g_tourIdx) {
                g_tourIdx--;
            } else if (g_tourIdx >= g_userTourPoints.size()) {
                g_tourIdx = 0;
            }
            if (g_tourPhase == TourPhase::WalkingToWaypoint) {
                const Waypoint& rmGoal = (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size())
                    ? g_tourDynDetours[g_tourDetourIdx] : g_userTourPoints[g_tourIdx];
                PlanWalkPath(g_myX, g_myZ, rmGoal.x, rmGoal.z, "REMOVE_TOUR_PT");
                g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                       static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                g_walkRecoveryStage = 0;
                g_walkSkipCount = 0;
                g_walkPrevErr = 0.0;
                if (!g_tourInDetour && idx == g_tourIdx) {
                    g_walkSteerState = WalkSteerState::AcquireHeading;
                    g_walkHasSample = false;
                }
            }
        }
    }
    if (g_radarInfoLbl) {
        wchar_t msg[128]{};
        swprintf_s(msg, L"Tur noktasi #%zu silindi | Kalan: %zu", idx + 1, g_userTourPoints.size());
        SetWindowTextW(g_radarInfoLbl, msg);
    }
    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
}

void ClearUserTourPoints() {
    g_tourRecording = false;
    g_tourRecHasHeading = false;
    g_tourRecHasPrev = false;
    if (g_btnTourRec) SetWindowTextW(g_btnTourRec, L"Rota Kaydet");
    g_userTourPoints.clear();
    SaveTourPoints();
    if (g_tourPhase != TourPhase::Off) StopTour();
    if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Tum tur noktalari temizlendi.");
    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
}

void LayoutControls(int w, int h);
void RebuildActiveTab();

void OpenOpportunitiesTab(HWND hwnd) {
    g_activeTab = 2;
    RebuildMispricedView();
    RebuildArbitrageView();
    TabCtrl_SetCurSel(g_tabCtrl, g_activeTab);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    LayoutControls(rc.right - rc.left, rc.bottom - rc.top);
}

void HandoffUserOpenToScanResume(uint64_t now) {
    if (g_pendingUserOpenSid != 0 && g_pendingUserOpenWaitClose) {
        const uint8_t closeOp = (g_pendingUserOpenCloseOp != 0) ? g_pendingUserOpenCloseOp : 0x08;
        g_scanServerOpenOp = (closeOp == 0x27) ? 0x23 : 0x05;
        g_scanCloseOp = closeOp;
        g_scanCloseRetrySent = g_pendingUserOpenCloseRetrySent;
        g_scanPhase = ScanPhase::WaitCloseConfirm;
        g_scanStepTick = (g_pendingUserOpenStartTick != 0) ? g_pendingUserOpenStartTick : now;
        const uint64_t remMs = (g_pendingUserOpenTick > g_scanStepTick) ? (g_pendingUserOpenTick - g_scanStepTick) : 160ULL;
        g_scanCloseDelayMs = static_cast<uint32_t>(std::clamp<uint64_t>(remMs, 120ULL, 1000ULL));
        g_scanSid = 0;
    } else if (g_userOpenSid != 0) {
        const uint8_t closeOp = g_userOpenInFlightBuy ? 0x27 : 0x08;
        SendPipeHex(closeOp == 0x27 ? "68 27" : "68 08");
        g_scanServerOpenOp = g_userOpenInFlightBuy ? 0x23 : 0x05;
        g_scanCloseOp = closeOp;
        g_scanCloseRetrySent = false;
        g_scanPhase = ScanPhase::WaitCloseConfirm;
        g_scanCloseDelayMs = g_userOpenInFlightBuy ? NextJitterMs(650, 750) : NextJitterMs(380, 460);
        g_scanStepTick = now;
        g_scanSid = 0;
    } else if (g_userServerOpenOp != 0) {
        g_scanServerOpenOp = g_userServerOpenOp;
    }
    g_userServerOpenOp = 0;
    g_userServerOpenSid = 0;
    g_userOpenSid = 0;
    g_userOpenInFlightBuy = false;
    g_userOpenRetryCount = 0;
    g_userOpenTriedAlt = false;
    g_userOpenPostStopPending = false;
    g_userOpenSentTick = 0;
    g_pendingUserOpenSid = 0;
    g_pendingUserOpenStage = PendingUserOpenStage::None;
    g_pendingUserOpenWaitClose = false;
    g_pendingUserOpenCloseOp = 0;
    g_pendingUserOpenCloseRetrySent = false;
    g_pendingUserOpenStartTick = 0;
    g_pendingUserOpenTick = 0;
}

void PumpPendingUserOpen(uint64_t now) {
    if (g_pendingUserOpenSid == 0 || g_pendingUserOpenStage == PendingUserOpenStage::None) return;
    if (!g_pipeConnected.load()) {
        g_pendingUserOpenSid = 0;
        g_pendingUserOpenStage = PendingUserOpenStage::None;
        g_pendingUserOpenWaitClose = false;
        g_pendingUserOpenCloseOp = 0;
        g_pendingUserOpenCloseRetrySent = false;
        g_pendingUserOpenStartTick = 0;
        return;
    }
    auto oit = g_merchants.find(g_pendingUserOpenSid);
    if (oit == g_merchants.end() || !oit->second.active) {
        g_pendingUserOpenSid = 0;
        g_pendingUserOpenStage = PendingUserOpenStage::None;
        g_pendingUserOpenWaitClose = false;
        g_pendingUserOpenCloseOp = 0;
        g_pendingUserOpenCloseRetrySent = false;
        g_pendingUserOpenStartTick = 0;
        return;
    }
    if (g_pendingUserOpenStage == PendingUserOpenStage::WaitCloseOrStopSettle) {
        if (g_pendingUserOpenWaitClose && !g_pendingUserOpenCloseRetrySent &&
            g_pendingUserOpenCloseOp != 0 && g_pendingUserOpenStartTick != 0 &&
            now >= g_pendingUserOpenStartTick + 320ULL) {
            SendPipeHex(g_pendingUserOpenCloseOp == 0x27 ? "68 27" : "68 08");
            g_pendingUserOpenCloseRetrySent = true;
        }
        if (now < g_pendingUserOpenTick || now < g_walkStopSettleUntilTick) return;
        const uint16_t openSid = g_pendingUserOpenSid;
        char tgt[32]{};
        snprintf(tgt, sizeof(tgt), "22 %02X %02X 01", openSid & 0xFF, (openSid >> 8) & 0xFF);
        SendPipeHex(tgt);
        g_pendingUserOpenWaitClose = false;
        g_pendingUserOpenCloseOp = 0;
        g_pendingUserOpenCloseRetrySent = false;
        g_pendingUserOpenStartTick = 0;
        g_pendingUserOpenStage = PendingUserOpenStage::WaitTargetSettle;
        g_pendingUserOpenTick = now + 40ULL;
        return;
    }
    if (g_pendingUserOpenStage == PendingUserOpenStage::WaitTargetSettle) {
        if (now < g_pendingUserOpenTick || now < g_walkStopSettleUntilTick) return;
        const uint16_t openSid = g_pendingUserOpenSid;
        const bool openBuy = g_pendingUserOpenBuy;
        g_pendingUserOpenSid = 0;
        g_pendingUserOpenStage = PendingUserOpenStage::None;
        g_pendingUserOpenWaitClose = false;
        g_pendingUserOpenCloseOp = 0;
        g_pendingUserOpenCloseRetrySent = false;
        g_pendingUserOpenStartTick = 0;
        g_userOpenSid = openSid;
        g_userOpenInFlightBuy = openBuy;
        g_userOpenSentTick = now;
        char op[32]{};
        snprintf(op, sizeof(op), "68 %02X %02X %02X",
            openBuy ? 0x23 : 0x05, openSid & 0xFF, (openSid >> 8) & 0xFF);
        SendPipeHex(op);
    }
}

void OpenMerchantInGame(uint16_t sid) {
    if (!g_pipeConnected.load()) {
        if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Proxy baglantisi yok");
        return;
    }
    auto it = g_merchants.find(sid);
    if (it == g_merchants.end() || !it->second.active) {
        if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Pazar artik aktif degil");
        return;
    }
    const uint64_t now = GetTickCount64();
    const bool preStopMoving =
        (g_tourPhase == TourPhase::Off && g_lastMoveTick != 0 && now >= g_lastMoveTick && (now - g_lastMoveTick) < 600ULL) ||
        (g_walkLast06Moving && g_lastPosPacketTick != 0 && now >= g_lastPosPacketTick && (now - g_lastPosPacketTick) < 1800ULL) ||
        g_keyWDown;
    if (g_tourPhase != TourPhase::Off) {
        StopTour();
    } else if (g_walking) {
        StopWalking();
    }
    // Pause active scan (without changing tabs) so TIMER_SCAN does not steal target or close the opened merchant
    if (!g_scanPaused) {
        g_scanPaused = true;
        if (g_btnPause) SetWindowTextW(g_btnPause, L"Taramaya Devam Et");
    }
    const bool recentWalkStop =
        preStopMoving ||
        (now < g_walkStopSettleUntilTick) ||
        (g_lastWalkStopTick != 0 && now >= g_lastWalkStopTick && (now - g_lastWalkStopTick) < 600ULL) ||
        (g_walkLast06Moving && g_lastPosPacketTick != 0 && now >= g_lastPosPacketTick && (now - g_lastPosPacketTick) < 1800ULL);
    bool needCloseConfirm = false;
    uint8_t closeOp = 0;
    uint64_t closeTimeoutMs = 0;
    uint64_t carryCloseStartTick = now;
    bool carryCloseRetrySent = false;
    if (g_pendingUserOpenSid != 0 && g_pendingUserOpenWaitClose && now < g_pendingUserOpenTick) {
        closeOp = (g_pendingUserOpenCloseOp != 0) ? g_pendingUserOpenCloseOp : 0x08;
        needCloseConfirm = true;
        closeTimeoutMs = g_pendingUserOpenTick - now;
        carryCloseStartTick = (g_pendingUserOpenStartTick != 0) ? g_pendingUserOpenStartTick : now;
        carryCloseRetrySent = g_pendingUserOpenCloseRetrySent;
    } else if (g_scanPhase == ScanPhase::WaitMerchantReply && g_scanSid != 0) {
        auto sit = g_merchants.find(g_scanSid);
        bool scanBuy = (sit != g_merchants.end() && sit->second.isBuying) || (g_scanServerOpenOp == 0x23);
        closeOp = scanBuy ? 0x27 : 0x08;
        SendPipeHex(scanBuy ? "68 27" : "68 08");
        needCloseConfirm = true;
        closeTimeoutMs = scanBuy ? 750ULL : 480ULL;
    } else if (g_scanPhase == ScanPhase::WaitCloseConfirm) {
        closeOp = (g_scanCloseOp != 0) ? g_scanCloseOp : ((g_scanServerOpenOp == 0x23) ? 0x27 : 0x08);
        if (closeOp == 0) closeOp = 0x08;
        if (g_scanServerOpenOp != 0 && (now >= g_scanStepTick + 150ULL)) {
            SendPipeHex(closeOp == 0x27 ? "68 27" : "68 08");
        }
        needCloseConfirm = true;
        closeTimeoutMs = (closeOp == 0x27) ? 750ULL : 480ULL;
    } else if (g_scanServerOpenOp != 0) {
        bool scanBuy = (g_scanServerOpenOp == 0x23);
        closeOp = scanBuy ? 0x27 : 0x08;
        SendPipeHex(scanBuy ? "68 27" : "68 08");
        needCloseConfirm = true;
        closeTimeoutMs = scanBuy ? 750ULL : 480ULL;
    } else if (g_userServerOpenOp != 0) {
        bool userBuy = (g_userServerOpenOp == 0x23);
        closeOp = userBuy ? 0x27 : 0x08;
        SendPipeHex(userBuy ? "68 27" : "68 08");
        needCloseConfirm = true;
        closeTimeoutMs = userBuy ? 750ULL : 480ULL;
    } else if (g_userOpenSid != 0) {
        closeOp = g_userOpenInFlightBuy ? 0x27 : 0x08;
        SendPipeHex(closeOp == 0x27 ? "68 27" : "68 08");
        needCloseConfirm = true;
        closeTimeoutMs = (closeOp == 0x27) ? 750ULL : 480ULL;
    }
    g_scanPhase = ScanPhase::Idle;
    g_scanSid = 0;
    g_scanCloseOp = 0;
    g_scanServerOpenOp = 0;
    g_scanCloseRetrySent = false;
    g_userServerOpenOp = 0;
    g_userServerOpenSid = 0;
    g_navSid = 0;
    g_walkSid = 0;
    g_userOpenSid = 0;
    g_userOpenInFlightBuy = false;
    g_userOpenRetryCount = 0;
    g_userOpenTriedAlt = false;
    g_userOpenPostStopPending = recentWalkStop;
    g_userOpenSentTick = 0;
    g_pendingUserOpenSid = 0;
    g_pendingUserOpenStage = PendingUserOpenStage::None;
    g_pendingUserOpenWaitClose = false;
    g_pendingUserOpenCloseOp = 0;
    g_pendingUserOpenCloseRetrySent = false;
    g_pendingUserOpenStartTick = 0;
    if (g_radarInfoLbl) {
        std::wstring sname = Utf8ToWide(it->second.sellerName);
        if (sname.size() > 40) sname.resize(40);
        wchar_t info[160]{};
        swprintf_s(info, L"PAZAR ACILIYOR (%s): %s%s0x%04X",
            it->second.isBuying ? L"BUY" : L"SELL",
            sname.c_str(), sname.empty() ? L"" : L" ", sid);
        SetWindowTextW(g_radarInfoLbl, info);
    }
    if (needCloseConfirm || now < g_walkStopSettleUntilTick) {
        uint64_t waitUntil = needCloseConfirm ? (now + closeTimeoutMs) : now;
        if (g_walkStopSettleUntilTick > waitUntil) waitUntil = g_walkStopSettleUntilTick;
        g_pendingUserOpenSid = sid;
        g_pendingUserOpenBuy = it->second.isBuying;
        g_pendingUserOpenWaitClose = needCloseConfirm;
        g_pendingUserOpenCloseOp = closeOp;
        g_pendingUserOpenCloseRetrySent = carryCloseRetrySent;
        g_pendingUserOpenStartTick = carryCloseStartTick;
        g_pendingUserOpenStage = PendingUserOpenStage::WaitCloseOrStopSettle;
        g_pendingUserOpenTick = waitUntil;
        return;
    }
    char tgt[32]{};
    snprintf(tgt, sizeof(tgt), "22 %02X %02X 01", sid & 0xFF, (sid >> 8) & 0xFF);
    SendPipeHex(tgt);
    g_userOpenSid = sid;
    g_userOpenInFlightBuy = it->second.isBuying;
    g_userOpenSentTick = now;
    char op[32]{};
    snprintf(op, sizeof(op), "68 %02X %02X %02X",
        it->second.isBuying ? 0x23 : 0x05, sid & 0xFF, (sid >> 8) & 0xFF);
    SendPipeHex(op);
}

bool ValidateOpportunitySide(uint16_t sid, bool expectBuy) {
    auto it = g_merchants.find(sid);
    if (it == g_merchants.end() || !it->second.active) {
        if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, expectBuy ? L"Alici pazari kapandi!" : L"Satici pazari kapandi!");
        RebuildActiveTab();
        return false;
    }
    if (it->second.isBuying != expectBuy) {
        if (g_radarInfoLbl) {
            SetWindowTextW(g_radarInfoLbl, expectBuy
                ? L"Dikkat: Bu pazar artik BUY degil, SELL pazara donmus!"
                : L"Dikkat: Bu pazar artik SELL degil, BUY pazara donmus!");
        }
        RebuildActiveTab();
        return false;
    }
    return true;
}

void StartWalkToSeller(uint16_t sid) {
    auto it = g_merchants.find(sid);
    if (it == g_merchants.end() || !it->second.active) {
        if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Pazar artik aktif degil");
        return;
    }
    if (!it->second.hasPos || !g_hasMyPos) {
        MessageBoxW(g_hwnd, L"Saticinin veya karakterinizin konumu henuz alinmadi.", L"Hedef", MB_OK | MB_ICONWARNING);
        return;
    }
    if (g_tourPhase == TourPhase::WalkingToOpportunity && g_walkSid == sid && g_walking) {
        if (!g_isTestPipeMode) FocusGameWindow();
        return;
    }
    if (g_tourPhase != TourPhase::Off) {
        StopTour();
    }
    uint16_t gx = it->second.posX;
    uint16_t gz = it->second.posZ;
    g_navSid = sid;
    g_walkSid = sid;
    g_oppGoalX = gx;
    g_oppGoalZ = gz;
    char tgt[32]{};
    snprintf(tgt, sizeof(tgt), "22 %02X %02X 01", sid & 0xFF, (sid >> 8) & 0xFF);
    SendPipeHex(tgt);

    int32_t dx = static_cast<int32_t>(gx) - static_cast<int32_t>(g_myX);
    int32_t dz = static_cast<int32_t>(gz) - static_cast<int32_t>(g_myZ);
    double distUnits = hypot(static_cast<double>(dx), static_cast<double>(dz));

    uint64_t now = GetTickCount64();
    SyncEstPosToMyPos(now);
    uint16_t appX = gx, appZ = gz;
    FindMerchantApproachPoint(gx, gz, g_myX, g_myZ, appX, appZ);
    PlanWalkPath(g_myX, g_myZ, appX, appZ, "START_SELLER");
    g_tourPhase = TourPhase::WalkingToOpportunity;
    g_tourActive = true;
    g_tourSnapCount = 0;
    g_tourSnapBackoffUntilTick = 0;
    g_walking = true;
    g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                           static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
    g_walkLastProgressTick = now;
    g_walkStuckCount = 0;
    g_walkRecoveryStage = 0;
    g_walkSkipCount = 0;
    g_walkRecoverySubPhase = 0;
    g_walkRecoveryUntilTick = 0;
    g_walkWStartTick = 0;
    g_walkPulsePauseUntil = 0;
    g_walkPostTurnCooldownUntil = 0;
    g_walkWait06AfterTurn = false;
    g_walkGot06AfterTurn = false;
    g_oppFinalReplanCount = 0;
    g_oppLastFinalReplanTick = 0;
    g_walkPrevMyX = g_myX;
    g_walkPrevMyZ = g_myZ;
    g_walkStuckFrozen = false;
    g_walkCrossedWaypoint = false;
    g_walkCrossedRouteId = 0;
    g_walkHasPrevReal06 = false;
    g_walkPrevReal06RouteId = 0;
    g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
    g_walkTurnsSinceProgress = 0;
    g_walkLastProgressCheckTick = now;
    g_walkApproachTapCooldownUntil = 0;
    g_walkSteerState = g_walkHeadingValid ? WalkSteerState::Steering : WalkSteerState::AcquireHeading;
    g_walkHasSample = false;
    g_walkPendingCalib = false;
    g_walkTurnWithW = false;
    g_walkTurnErrSign = 1.0;
    g_walkPrevErr = 0.0;
    g_walkTurnEndTick = 0;

    double distM = distUnits / 10.0;
    const wchar_t* dirNS = (dz > 20) ? L"Kuzey" : (dz < -20 ? L"Guney" : L"");
    const wchar_t* dirEW = (dx > 20) ? L"Dogu" : (dx < -20 ? L"Bati" : L"");

    wchar_t info[200]{};
    std::wstring sname = Utf8ToWide(it->second.sellerName);
    if (sname.size() > 40) sname.resize(40);
    swprintf_s(info, L"HEDEF (%s): %s%s0x%04X | %.1fm (%s%s%s) | %zu A* adim (Gidiliyor)",
        it->second.isBuying ? L"BUY" : L"SELL",
        sname.c_str(), sname.empty() ? L"" : L" ", sid, distM,
        dirNS, (dirNS[0] && dirEW[0]) ? L"-" : L"", dirEW[0] ? dirEW : (dirNS[0] ? L"" : L"Yakin"),
        g_walkPath.size());
    if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, info);
    if (!g_isTestPipeMode) FocusGameWindow();
    UpdateStatusBar();
    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
}

void SendMoveStepPacket(uint16_t wx, uint16_t wz, uint16_t cx, uint16_t cz, uint16_t speed, uint8_t echo) {
    char hex[64]{};
    snprintf(hex, sizeof(hex),
        "06 %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X 00",
        wx & 0xFF, (wx >> 8) & 0xFF, wz & 0xFF, (wz >> 8) & 0xFF,
        g_myY & 0xFF, (g_myY >> 8) & 0xFF,
        speed & 0xFF, (speed >> 8) & 0xFF, echo,
        cx & 0xFF, (cx >> 8) & 0xFF, cz & 0xFF, (cz >> 8) & 0xFF,
        g_myY & 0xFF, (g_myY >> 8) & 0xFF);
    SendPipeHex(hex);
}

void LoadHistoryFile(const wchar_t* path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER fsize{};
    if (GetFileSizeEx(h, &fsize) && fsize.QuadPart > 0) {
        constexpr LONGLONG kMaxFullRead = 32LL * 1024LL * 1024LL;
        constexpr DWORD kTailRead = 8u * 1024u * 1024u;
        DWORD toRead = 0;
        bool seekedTail = false;
        if (fsize.QuadPart < kMaxFullRead) {
            toRead = static_cast<DWORD>(fsize.QuadPart);
        } else {
            LARGE_INTEGER off{};
            off.QuadPart = fsize.QuadPart - static_cast<LONGLONG>(kTailRead);
            if (SetFilePointerEx(h, off, nullptr, FILE_BEGIN)) {
                toRead = kTailRead;
                seekedTail = true;
            }
        }
        if (toRead > 0) {
            std::string buf(toRead, '\0');
            DWORD read = 0;
            if (ReadFile(h, buf.data(), toRead, &read, nullptr) && read > 0) {
                size_t pos = 0;
                if (seekedTail) {
                    size_t firstNl = buf.find('\n', 0);
                    pos = (firstNl != std::string::npos && firstNl < read) ? (firstNl + 1) : read;
                } else if (read >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF &&
                           static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) {
                    pos = 3;
                }
                while (pos < read) {
                    size_t nl = buf.find('\n', pos);
                    if (nl == std::string::npos || nl > read) nl = read;
                    std::string_view line(buf.data() + pos, nl - pos);
                    pos = nl + 1;
                    if (line.find("\"SELL\"") == std::string_view::npos) continue;
                    size_t pId = line.find("\"item_id\":");
                    size_t pPr = line.find("\"price\":");
                    if (pId == std::string_view::npos || pPr == std::string_view::npos) continue;
                    uint32_t id = strtoul(line.data() + pId + 10, nullptr, 10);
                    uint32_t pr = strtoul(line.data() + pPr + 8, nullptr, 10);
                    if (id != 0 && pr > 0) {
                        g_histStats[id].AddSell(pr);
                    }
                }
            }
        }
    }
    CloseHandle(h);
}

bool AreHistoryFilesLikelyDuplicate(const wchar_t* pathA, const wchar_t* pathB) {
    HANDLE hA = CreateFileW(pathA, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hA == INVALID_HANDLE_VALUE) return false;
    HANDLE hB = CreateFileW(pathB, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hB == INVALID_HANDLE_VALUE) {
        CloseHandle(hA);
        return false;
    }

    bool dup = false;
    BY_HANDLE_FILE_INFORMATION fiA{}, fiB{};
    if (GetFileInformationByHandle(hA, &fiA) && GetFileInformationByHandle(hB, &fiB)) {
        if (fiA.dwVolumeSerialNumber == fiB.dwVolumeSerialNumber &&
            fiA.nFileIndexHigh == fiB.nFileIndexHigh &&
            fiA.nFileIndexLow == fiB.nFileIndexLow) {
            dup = true;
        } else if (fiA.nFileSizeHigh == fiB.nFileSizeHigh &&
                   fiA.nFileSizeLow == fiB.nFileSizeLow) {
            const uint64_t sz = (static_cast<uint64_t>(fiA.nFileSizeHigh) << 32) | fiA.nFileSizeLow;
            if (sz == 0) {
                dup = true;
            } else {
                constexpr DWORD kSample = 4096;
                DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(sz, kSample));
                std::string headA(toRead, '\0'), headB(toRead, '\0');
                DWORD rA = 0, rB = 0;
                if (ReadFile(hA, headA.data(), toRead, &rA, nullptr) &&
                    ReadFile(hB, headB.data(), toRead, &rB, nullptr) &&
                    rA == rB && rA > 0 && memcmp(headA.data(), headB.data(), rA) == 0) {
                    if (sz <= kSample) {
                        dup = true;
                    } else {
                        LARGE_INTEGER off{};
                        off.QuadPart = static_cast<LONGLONG>(sz - kSample);
                        std::string tailA(kSample, '\0'), tailB(kSample, '\0');
                        DWORD rtA = 0, rtB = 0;
                        if (SetFilePointerEx(hA, off, nullptr, FILE_BEGIN) &&
                            SetFilePointerEx(hB, off, nullptr, FILE_BEGIN) &&
                            ReadFile(hA, tailA.data(), kSample, &rtA, nullptr) &&
                            ReadFile(hB, tailB.data(), kSample, &rtB, nullptr) &&
                            rtA == rtB && rtA > 0 && memcmp(tailA.data(), tailB.data(), rtA) == 0) {
                            dup = true;
                        }
                    }
                }
            }
        }
    }
    CloseHandle(hB);
    CloseHandle(hA);
    return dup;
}

void LoadHistoryWithBackup(const wchar_t* path) {
    if (!path || !path[0]) return;
    std::wstring rotPath = std::wstring(path) + L".1";
    // Rotasyon MoveFileExW ile olusturuldugu icin .1 daha eski ve ayrik veridir;
    // yalnizca ayni/kopya dosya olmadigi dogrulandiginda once .1 yuklenir.
    if (!AreHistoryFilesLikelyDuplicate(rotPath.c_str(), path)) {
        LoadHistoryFile(rotPath.c_str());
    }
    LoadHistoryFile(path);
}

void RecordHistorySlots(uint16_t sid, bool isBuy, const std::vector<MerchantSlot>& slots) {
    if (g_histSeenSession.size() > 100000) g_histSeenSession.clear();
    std::string batch;
    std::string ts = NowTimestamp();
    for (const auto& sl : slots) {
        if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
        uint64_t sig = (static_cast<uint64_t>(sl.itemId) << 32)
            ^ (static_cast<uint64_t>(sl.price) * 0x9E3779B97F4A7C15ULL)
            ^ (static_cast<uint64_t>(sid) * 0xBF58476D1CE4E5B9ULL)
            ^ (isBuy ? 1ULL : 0ULL);
        if (!g_histSeenSession.insert(sig).second) continue;
        if (!isBuy) {
            g_histStats[sl.itemId].AddSell(sl.price);
        }
        char line[160]{};
        snprintf(line, sizeof(line), "{\"ts\":\"%s\",\"item_id\":%u,\"side\":\"%s\",\"price\":%u}\n",
            ts.c_str(), sl.itemId, isBuy ? "BUY" : "SELL", sl.price);
        batch += line;
    }
    if (batch.empty() || !g_historyPath[0]) return;
    EnqueueHistoryAppendAsync(std::move(batch));
}

void RebuildActiveTab() {
    // Active tab's view builder runs last so shared summary label (g_arbSummaryLbl) matches the visible tab
    if (g_activeTab == kTabArbitrage) {
        RebuildMispricedView();
        RebuildArbitrageView();
    } else if (g_activeTab >= kTabMispriced) {
        RebuildArbitrageView();
        RebuildMispricedView();
    } else {
        RebuildArbitrageView();
        RebuildMispricedView();
        RebuildListView();
    }
    g_viewDirty = false;
}

void HandlePacketHexEvent(const std::string& hexStr) {
    std::vector<uint8_t> pkt = ParseHexBytes(hexStr);
    if (pkt.size() < 2) return;

    bool needRefresh = false;

    // 06 <x:u16> <z:u16> <y:u16> ... (WIZ_MOVE: update player pos & re-evaluate nearby)
    if (pkt[0] == 0x06 && pkt.size() >= 7) {
        const bool hadPrevReal06 = g_hasMyPos;
        const uint16_t prevReal06X = g_myX;
        const uint16_t prevReal06Z = g_myZ;
        const uint64_t prevPosTick = g_lastPosPacketTick;
        if (pkt.size() >= 14) {
            g_myX = ReadU16(&pkt[10]);
            g_myZ = ReadU16(&pkt[12]);
            if (pkt.size() >= 16) {
                uint16_t y = ReadU16(&pkt[14]);
                if (y > 0) g_myY = y;
            }
        } else {
            g_myX = ReadU16(&pkt[1]);
            g_myZ = ReadU16(&pkt[3]);
            uint16_t y = ReadU16(&pkt[5]);
            if (y > 0) g_myY = y;
        }
        g_hasMyPos = true;
        if (g_tourRecording) {
            if (ProcessTourRecordSample(g_userTourPoints, g_tourRecHasHeading, g_tourRecLastHeading,
                                        g_tourRecHasPrev, g_tourRecPrevX, g_tourRecPrevZ, g_myX, g_myZ)) {
                if (g_radarInfoLbl) {
                    wchar_t rmsg[160]{};
                    swprintf_s(rmsg, L"Rota kaydediliyor... %zu nokta (%u, %u)", g_userTourPoints.size(), g_myX, g_myZ);
                    SetWindowTextW(g_radarInfoLbl, rmsg);
                }
                if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
            }
        }
        uint64_t now = GetTickCount64();
        SyncEstPosToMyPos(now);
        g_lastPosPacketTick = now;
        g_walkPulsePauseUntil = 0;
        const double stepReal06Dist = hadPrevReal06
            ? hypot(static_cast<double>(g_myX) - static_cast<double>(prevReal06X),
                    static_cast<double>(g_myZ) - static_cast<double>(prevReal06Z))
            : 0.0;
        if (hadPrevReal06 && stepReal06Dist <= 260.0) {
            g_walkPrevReal06X = prevReal06X;
            g_walkPrevReal06Z = prevReal06Z;
            g_walkHasPrevReal06 = true;
            g_walkPrevReal06RouteId = g_walkRouteId;
            g_walkPrevReal06PathIdx = g_walkPathIdx;
        } else {
            g_walkHasPrevReal06 = false;
            g_walkPrevReal06RouteId = 0;
            g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
        }
        int16_t spd06 = (pkt.size() >= 10) ? static_cast<int16_t>(ReadU16(&pkt[7])) : 90;
        uint8_t mt06 = (pkt.size() >= 10) ? pkt[9] : 1;
        bool isForward06 = (pkt.size() < 10) || ((mt06 == 1 || mt06 == 3) && spd06 > 0);
        if (pkt.size() >= 10) {
            const bool wasMoving06 = g_walkLast06Moving;
            if (spd06 <= 0 && (mt06 != 0 || !g_keyWDown || (now - g_walkWStartTick >= 250))) {
                g_walkLast06Moving = false;
                g_lastMoveTick = 0;
                const bool pendingUserStopConfirm = (g_pendingUserOpenSid != 0 &&
                    g_lastWalkStopTick != 0 && now >= g_lastWalkStopTick && (now - g_lastWalkStopTick < 1200ULL));
                if (wasMoving06 || g_walking || pendingUserStopConfirm) {
                    g_lastWalkStopTick = now;
                    if (g_pendingUserOpenSid != 0) {
                        g_userOpenPostStopPending = true;
                    }
                }
                if (g_pendingUserOpenSid != 0) {
                    g_walkStopSettleUntilTick = 0;
                    if (g_pendingUserOpenStage == PendingUserOpenStage::WaitCloseOrStopSettle &&
                        !g_pendingUserOpenWaitClose && g_userOpenRetryCount == 0) {
                        g_pendingUserOpenTick = 0;
                    }
                } else if (!g_walking && wasMoving06) {
                    g_walkStopSettleUntilTick = now + 90ULL;
                } else {
                    g_walkStopSettleUntilTick = 0;
                }
                g_walkStuckFrozen = false;
                if (g_pendingUserOpenSid != 0) PumpPendingUserOpen(now);
            } else if (mt06 != 0 && spd06 > 0) {
                g_walkLast06Moving = true;
                if (stepReal06Dist >= 5.0 || mt06 == 1) {
                    g_walkStuckFrozen = false;
                } else if (g_walking && g_keyWDown && g_walkSteerState == WalkSteerState::Steering &&
                           mt06 == 3 && g_walkWStartTick != 0 && prevPosTick >= g_walkWStartTick &&
                           (now - prevPosTick >= 800ULL) && stepReal06Dist < 5.0) {
                    g_walkStuckFrozen = true;
                }
                // mt06==1 (walk start) reports half-speed (45) even though char may run at 90; mt06==3 reports true cruising speed (45 walk / 90 run)
                if (mt06 == 3 && spd06 >= 20) {
                    g_walkEstSpeed = std::max(20.0, std::min(180.0, static_cast<double>(spd06)));
                }
            }
        } else {
            g_walkLast06Moving = g_keyWDown;
        }
        if (g_walking && g_tourPhase == TourPhase::WalkingToWaypoint &&
            hadPrevReal06 && stepReal06Dist >= 8.0 && stepReal06Dist <= 260.0 && !g_userTourPoints.empty()) {
            const Waypoint* wpPtr06 = (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size())
                ? &g_tourDynDetours[g_tourDetourIdx]
                : ((g_tourIdx < g_userTourPoints.size()) ? &g_userTourPoints[g_tourIdx] : nullptr);
            if (wpPtr06) {
                double d2Seg = ClosestDistSqPointToSeg(
                    static_cast<double>(prevReal06X), static_cast<double>(prevReal06Z),
                    static_cast<double>(g_myX), static_cast<double>(g_myZ),
                    static_cast<double>(wpPtr06->x), static_cast<double>(wpPtr06->z));
                if (d2Seg <= 32.0 * 32.0) {
                    g_walkCrossedWaypoint = true;
                    g_walkCrossedRouteId = g_walkRouteId;
                }
            }
        }
        if (!g_walking && g_tourPhase == TourPhase::Off && isForward06) {
            g_lastMoveTick = now;
        }
        if (!g_walking && g_tourPhase == TourPhase::ScanningHere && isForward06) {
            g_walkHeadingValid = false;
        }
        // Track real position movement while steering so normal walking never triggers false stall recovery
        if (g_walking && g_keyWDown && g_walkSteerState == WalkSteerState::Steering && !g_walkWait06AfterTurn) {
            if (g_walkPrevMyX == 0 && g_walkPrevMyZ == 0) {
                g_walkPrevMyX = g_myX;
                g_walkPrevMyZ = g_myZ;
            } else {
                double stepMoved = hypot(static_cast<double>(g_myX) - static_cast<double>(g_walkPrevMyX),
                                         static_cast<double>(g_myZ) - static_cast<double>(g_walkPrevMyZ));
                if (stepMoved >= 10.0) {
                    g_walkPrevMyX = g_myX;
                    g_walkPrevMyZ = g_myZ;
                    g_walkStuckFrozen = false;
                    g_walkLastProgressCheckTick = GetTickCount64();
                    g_walkApproachTapCooldownUntil = 0;
                    double curDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                           static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                    if (curDist < g_walkBestDist - 2.0) {
                        g_walkBestDist = curDist;
                        g_walkLastProgressTick = now;
                        g_walkTurnsSinceProgress = 0;
                    }
                }
            }
        }
        if (g_walking &&
            (g_walkSteerState == WalkSteerState::AcquireHeading ||
             g_walkSteerState == WalkSteerState::Steering ||
             (g_walkSteerState == WalkSteerState::Recovery && g_walkRecoverySubPhase == 99))) {
            bool gotHeading = false;
            double newHeading = 0.0;

            // Instant heading from SEND|06 lookahead vector (WillPos - CurPos) when moving forward
            if (pkt.size() >= 16) {
                if ((mt06 == 1 || mt06 == 3) && spd06 > 0) {
                    uint16_t wx = ReadU16(&pkt[1]);
                    uint16_t wz = ReadU16(&pkt[3]);
                    double wdx = static_cast<double>(wx) - static_cast<double>(g_myX);
                    double wdz = static_cast<double>(wz) - static_cast<double>(g_myZ);
                    if (hypot(wdx, wdz) >= 20.0) {
                        newHeading = atan2(wdx, wdz);
                        gotHeading = true;
                    }
                }
            }

            if (!gotHeading && isForward06 && g_keyWDown && !g_keyADown && !g_keyDDown && !g_keySDown) {
                const bool likelyWallBlocked = (hadPrevReal06 && stepReal06Dist < 15.0);
                if (!g_walkHasSample) {
                    g_walkSampleX = g_myX;
                    g_walkSampleZ = g_myZ;
                    g_walkHasSample = true;
                } else if (!likelyWallBlocked) {
                    double dxMove = static_cast<double>(g_myX) - static_cast<double>(g_walkSampleX);
                    double dzMove = static_cast<double>(g_myZ) - static_cast<double>(g_walkSampleZ);
                    double moveDist = hypot(dxMove, dzMove);
                    const double minSampleDist = g_walkHeadingValid ? 24.0 : 8.0;
                    if (moveDist >= minSampleDist) {
                        newHeading = atan2(dxMove, dzMove);
                        gotHeading = true;
                    }
                }
            }

            const bool postTurnCalibWindow = (mt06 == 1 && now >= g_walkTurnEndTick) ||
                                             (mt06 == 3 && now >= g_walkTurnEndTick + 80ULL);
            const bool pktTooEarlyPostTurn = g_walkWait06AfterTurn && !postTurnCalibWindow;
            if (gotHeading && !pktTooEarlyPostTurn) {
                g_walkSampleX = g_myX;
                g_walkSampleZ = g_myZ;
                g_walkHasSample = true;
                if (g_walkPendingCalib && g_walkSteerState != WalkSteerState::Recovery &&
                    (mt06 == 1 || mt06 == 3) && spd06 > 0 && postTurnCalibWindow) {
                    double dHeadSigned = WrapPi(newHeading - g_walkPreTurnHeading);
                    double signedCmd = g_walkPrevErr * g_walkTurnSign;
                    double turnDurSec = static_cast<double>(g_walkTurnEndTick > g_walkTurnStartTick ? (g_walkTurnEndTick - g_walkTurnStartTick) : 0) / 1000.0;
                    const uint64_t settleDelayMs = (now >= g_walkTurnEndTick) ? (now - g_walkTurnEndTick) : 0ULL;
                    if (g_diagEnabled) {
                        const uint64_t realTurnMs = (g_walkTurnEndTick > g_walkTurnStartTick)
                            ? (g_walkTurnEndTick - g_walkTurnStartTick) : 0ULL;
                        char dline[224]{};
                        snprintf(dline, sizeof(dline),
                            "%llu TURN_END routeId=%llu durMs=%llu startHead=%.3f endHead=%.3f meas=REAL\n",
                            static_cast<unsigned long long>(now),
                            static_cast<unsigned long long>(g_walkRouteId),
                            static_cast<unsigned long long>(realTurnMs),
                            g_walkPreTurnHeading, newHeading);
                        EnqueueDiagLine(dline);
                    }
                    if (!g_walkTurnSignLocked && turnDurSec >= 0.05 && settleDelayMs <= 1800ULL &&
                        fabs(dHeadSigned) >= 0.12 && fabs(dHeadSigned) <= 2.95) {
                        if ((dHeadSigned * signedCmd) < 0.0) {
                            g_walkTurnSign = -g_walkTurnSign;
                        }
                        g_walkTurnSignLocked = true;
                    }
                    const bool signMatches = (!g_walkTurnSignLocked) || ((dHeadSigned * g_walkTurnErrSign) > 0.0) || (fabs(dHeadSigned) >= 2.2);
                    if (signMatches && turnDurSec >= 0.03 && turnDurSec <= 2.75 && settleDelayMs <= 1800ULL &&
                        fabs(dHeadSigned) >= 0.08 && fabs(dHeadSigned) <= 2.95) {
                        double measRate = std::max(0.7, std::min(5.5, fabs(dHeadSigned) / turnDurSec));
                        double alpha = (g_walkCalibCount < 3) ? 0.50 : 0.25;
                        g_walkYawRate = (1.0 - alpha) * g_walkYawRate + alpha * measRate;
                        g_walkCalibCount++;
                        if ((g_walkCalibCount % 8) == 0) SaveYawRateCalib();
                    }
                    g_walkPendingCalib = false;
                    g_walkTurnWithW = false;
                    g_walkTurnErrSign = 1.0;
                }
                if (g_walkWait06AfterTurn && postTurnCalibWindow) {
                    g_walkGot06AfterTurn = true;
                    if (now >= g_walkTurnEndTick + walkcfg::kPostTurnMinSettleMs) {
                        if (g_diagEnabled) {
                            const uint64_t waitMs = (now >= g_walkTurnEndTick) ? (now - g_walkTurnEndTick) : 0ULL;
                            const long long age06Ms = (g_lastPosPacketTick > 0 && now >= g_lastPosPacketTick)
                                ? static_cast<long long>(now - g_lastPosPacketTick) : -1LL;
                            char dline[192]{};
                            snprintf(dline, sizeof(dline),
                                "%llu POST_TURN_EXIT reason=FRESH_06 waitMs=%llu last06AgeMs=%lld\n",
                                static_cast<unsigned long long>(now),
                                static_cast<unsigned long long>(waitMs), age06Ms);
                            EnqueueDiagLine(dline);
                        }
                        g_walkPostTurnCooldownUntil = 0;
                        g_walkWait06AfterTurn = false;
                    }
                }
                g_walkHeadingAngle = newHeading;
                g_walkHeadingValid = true;
                if (g_walkSteerState == WalkSteerState::AcquireHeading) {
                    g_walkSteerState = WalkSteerState::Steering;
                    g_walkWStartTick = now;
                    g_walkLastProgressTick = now;
                    g_walkPrevErr = 0.0;
                    g_walkPrevMyX = g_myX;
                    g_walkPrevMyZ = g_myZ;
                    g_walkStuckFrozen = false;
                    g_walkLastProgressCheckTick = GetTickCount64();
                    g_walkApproachTapCooldownUntil = 0;
                }
            }
        }
        RequestReevaluateNearbyMerchants(false);
        UpdateStatusBar();
    }
    // 1E <x:u16> <z:u16> <y:u16> (WIZ_WARP / Town: update player pos immediately & re-target nearby!)
    else if (pkt[0] == 0x1E && pkt.size() >= 5) {
        uint16_t prevMyX1E = g_myX;
        uint16_t prevMyZ1E = g_myZ;
        g_myX = ReadU16(&pkt[1]);
        g_myZ = ReadU16(&pkt[3]);
        double snapJumpDist = g_hasMyPos ? hypot(static_cast<double>(g_myX) - static_cast<double>(prevMyX1E),
                                               static_cast<double>(g_myZ) - static_cast<double>(prevMyZ1E)) : 0.0;
        if (pkt.size() >= 7) {
            uint16_t y = ReadU16(&pkt[5]);
            if (y > 0) g_myY = y;
        }
        g_hasMyPos = true;
        g_walkHasPrevReal06 = false;
        g_walkPrevReal06RouteId = 0;
        g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
        g_walkCrossedWaypoint = false;
        g_walkCrossedRouteId = 0;
        SyncEstPosToMyPos(GetTickCount64());
        if (g_tourRecording) {
            g_tourRecHasPrev = false;
            g_tourRecHasHeading = false;
        }
        if (g_scanPhase == ScanPhase::WaitMerchantReply) {
            SendPipeHex("68 08");
            SendPipeHex("68 27");
        }
        bool justOpenedOpp = false;
        if (g_tourPhase == TourPhase::WalkingToWaypoint) {
            const Waypoint* wpPtr = (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size())
                ? &g_tourDynDetours[g_tourDetourIdx]
                : ((g_tourIdx < g_userTourPoints.size()) ? &g_userTourPoints[g_tourIdx] : nullptr);
            uint16_t finalX = wpPtr ? wpPtr->x : g_walkTargetX;
            uint16_t finalZ = wpPtr ? wpPtr->z : g_walkTargetZ;
            double dx = static_cast<double>(finalX) - static_cast<double>(g_myX);
            double dz = static_cast<double>(finalZ) - static_cast<double>(g_myZ);
            double dist = hypot(dx, dz);
            if (dist <= 28.0) {
                StopWalking();
                g_tourSnapCount = 0;
                g_tourPhase = TourPhase::ScanningHere;
                g_tourWaitStart = GetTickCount64();
                g_tourBubbleDoneTick = 0;
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Oto-Tur: Noktaya ulasildi, taraniyor...");
            } else {
                g_tourSnapCount++;
                uint64_t nowSnap = GetTickCount64();
                if (g_diagEnabled && g_walkSteerState == WalkSteerState::Recovery) {
                    LogDiagRecoveryExit(nowSnap, g_walkRouteId, g_walkPathIdx, g_walkRecoverySubPhase, "replan", g_myX, g_myZ);
                }
                if (g_diagEnabled) ResetDiagWallNearTracker();
                g_navMap.RecordStuckPoint(g_myX, g_myZ, g_walkPath, g_walkPathIdx, nowSnap);
                PlanWalkPath(g_myX, g_myZ, finalX, finalZ, "SNAP_1E_WP");
                uint32_t shift = static_cast<uint32_t>(std::min(g_tourSnapCount - 1, 3));
                uint64_t snapBackoffMs = std::min<uint64_t>(5000ULL, 400ULL * (1ULL << shift)) + NextJitterMs(80, 220);
                g_tourSnapBackoffUntilTick = nowSnap + snapBackoffMs;
                ReleaseAllWalkKeys();
                g_walkSteerState = WalkSteerState::AcquireHeading;
                g_walkHeadingValid = false;
                g_walkHasSample = false;
                g_walkPendingCalib = false;
                g_walkTurnWithW = false;
                g_walkTurnErrSign = 1.0;
                g_walkPrevErr = 0.0;
                g_walkWStartTick = 0;
                g_walkPulsePauseUntil = 0;
                g_walkPostTurnCooldownUntil = 0;
                g_walkWait06AfterTurn = false;
                g_walkGot06AfterTurn = false;
                g_walkStuckFrozen = false;
                g_walkApproachTapCooldownUntil = 0;
                g_walkTurnEndTick = 0;
                g_turnUntilTick = 0;
                g_walkRecoveryStage = 0;
                g_walkRecoverySubPhase = 0;
                g_walkRecoveryUntilTick = 0;
                g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                       static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                g_walkLastProgressTick = g_tourSnapBackoffUntilTick;
                if (g_radarInfoLbl) {
                    wchar_t smsg[160]{};
                    swprintf_s(smsg, L"Oto-Tur: 1E geri atma (#%d), %.1fs bekleniyor...",
                        g_tourSnapCount, static_cast<double>(snapBackoffMs) / 1000.0);
                    SetWindowTextW(g_radarInfoLbl, smsg);
                }
            }
        } else if (g_tourPhase == TourPhase::WalkingToOpportunity) {
            double distGoal = hypot(static_cast<double>(g_oppGoalX) - static_cast<double>(g_myX),
                                    static_cast<double>(g_oppGoalZ) - static_cast<double>(g_myZ));
            if (distGoal <= 40.0) {
                const uint16_t arrived = g_walkSid;
                const uint16_t merchXSnap = g_oppGoalX;
                const uint16_t merchZSnap = g_oppGoalZ;
                g_oppFinalReplanCount = 0;
                g_oppLastFinalReplanTick = 0;
                if (g_diagEnabled) {
                    char dline[192]{};
                    snprintf(dline, sizeof(dline),
                        "%llu OPP_IN_RANGE_OPEN sid=0x%04X dist=%.1f my=(%u,%u) merch=(%u,%u)\n",
                        static_cast<unsigned long long>(GetTickCount64()),
                        arrived, distGoal, g_myX, g_myZ, merchXSnap, merchZSnap);
                    EnqueueDiagLine(dline);
                }
                StopTour();
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"FIRSAT ULASILDI! Pazar aciliyor...");
                if (arrived != 0) OpenMerchantInGame(arrived);
                justOpenedOpp = true;
            } else if (snapJumpDist < 250.0 && g_tourSnapCount < 2) {
                g_tourSnapCount++;
                uint64_t nowSnap = GetTickCount64();
                g_navMap.RecordStuckPoint(g_myX, g_myZ, g_walkPath, g_walkPathIdx, nowSnap);
                if (g_diagEnabled && g_walkSteerState == WalkSteerState::Recovery) {
                    LogDiagRecoveryExit(nowSnap, g_walkRouteId, g_walkPathIdx, g_walkRecoverySubPhase, "replan", g_myX, g_myZ);
                }
                if (g_diagEnabled) ResetDiagWallNearTracker();
                uint16_t snapAppX = g_oppGoalX, snapAppZ = g_oppGoalZ;
                FindMerchantApproachPoint(g_oppGoalX, g_oppGoalZ, g_myX, g_myZ, snapAppX, snapAppZ);
                PlanWalkPath(g_myX, g_myZ, snapAppX, snapAppZ, "SNAP_1E_OPP");
                g_tourSnapBackoffUntilTick = nowSnap + 550ULL;
                ReleaseAllWalkKeys();
                g_walkSteerState = WalkSteerState::AcquireHeading;
                g_walkHeadingValid = false;
                g_walkHasSample = false;
                g_walkPendingCalib = false;
                g_walkPrevErr = 0.0;
                g_walkWStartTick = 0;
                g_walkPulsePauseUntil = 0;
                g_walkPostTurnCooldownUntil = 0;
                g_walkWait06AfterTurn = false;
                g_walkGot06AfterTurn = false;
                g_walkStuckFrozen = false;
                g_walkApproachTapCooldownUntil = 0;
                g_walkTurnEndTick = 0;
                g_turnUntilTick = 0;
                g_walkRecoveryStage = 0;
                g_walkRecoverySubPhase = 0;
                g_walkRecoveryUntilTick = 0;
                g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                       static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                g_walkLastProgressTick = g_tourSnapBackoffUntilTick;
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Hedef yuruyusu: 1E engel rotasi yenileniyor...");
            } else {
                StopTour();
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Hedef yuruyusu iptal (1E snap)");
            }
        } else if (g_walking) {
            StopWalking();
        }
        if (g_tourPhase == TourPhase::Off && g_navSid != 0 && g_radarInfoLbl) {
            SetWindowTextW(g_radarInfoLbl, L"Harita: Tekerlek=Zoom | Tik=Filtre/Git | SagTik=Temizle\nYesil=Tarandi Turkuaz=Buy Sari=Sira Gri=Menzil Disi Turuncu=Acilamadi Pembe=Mesgul");
        }
        g_scanQueue.clear();
        g_inQueue.clear();
        g_scanPhase = ScanPhase::Idle;
        g_scanSid = 0;
        g_scanCloseOp = 0;
        g_scanServerOpenOp = 0;
        g_scanCloseRetrySent = false;
        if (snapJumpDist >= 250.0) {
            g_userServerOpenOp = 0;
            g_userServerOpenSid = 0;
        }
        if (!justOpenedOpp) {
            g_userOpenSid = 0;
            g_userOpenInFlightBuy = false;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
            g_pendingUserOpenSid = 0;
            g_pendingUserOpenStage = PendingUserOpenStage::None;
            g_pendingUserOpenWaitClose = false;
            g_pendingUserOpenCloseOp = 0;
            g_pendingUserOpenCloseRetrySent = false;
            g_pendingUserOpenStartTick = 0;
        }
        if (g_tourPhase != TourPhase::WalkingToOpportunity) {
            g_navSid = 0;
            g_walkSid = 0;
        }
        ReevaluateNearbyMerchants();
        g_viewDirty = true;
        UpdateStatusBar();
    }
    // 22 <sid:u16> ... (WIZ_TARGET_HP: instant target-settle trigger)
    else if (pkt[0] == 0x22 && pkt.size() >= 3) {
        uint16_t sid = ReadU16(&pkt[1]);
        if (g_pendingUserOpenSid == sid &&
            g_pendingUserOpenStage == PendingUserOpenStage::WaitTargetSettle) {
            const uint64_t now22 = GetTickCount64();
            g_pendingUserOpenTick = std::max(now22, g_walkStopSettleUntilTick);
            PumpPendingUserOpen(now22);
        }
        if (g_scanPhase == ScanPhase::WaitTargetSettle && sid == g_scanSid && !g_scanPaused) {
            const uint64_t now22Scan = GetTickCount64();
            if (IsActivelyMovingForScan(now22Scan)) {
                uint16_t deferredSid = g_scanSid;
                g_scanPhase = ScanPhase::Idle;
                g_scanSid = 0;
                if (deferredSid != 0) QueueSellerScanFront(deferredSid);
            } else {
                auto mit = g_merchants.find(g_scanSid);
                if (mit != g_merchants.end() && mit->second.active) {
                    bool isBuy = mit->second.isBuying;
                    char hex[32]{};
                    snprintf(hex, sizeof(hex), "68 %02X %02X %02X",
                        isBuy ? 0x23 : 0x05, g_scanSid & 0xFF, (g_scanSid >> 8) & 0xFF);
                    SendPipeHex(hex);
                    g_scanPhase = ScanPhase::WaitMerchantReply;
                    g_scanStepTick = now22Scan;
                } else {
                    g_scanPhase = ScanPhase::Idle;
                    g_scanSid = 0;
                    g_scanCloseOp = 0;
                }
            }
        }
    }
    // 07 02 00 <sid:u16> (WIZ_USER_INOUT remove: clear ghost merchant)
    else if (pkt[0] == 0x07 && pkt[1] == 0x02 && pkt.size() >= 5) {
        uint16_t sid = ReadU16(&pkt[3]);
        if (sid != 0 && (sid == g_navSid || sid == g_walkSid)) {
            if (g_tourPhase == TourPhase::WalkingToOpportunity) StopTour();
            else StopWalking();
            if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Hedef pazar bolgeden ayrildi");
        }
        if (sid == g_scanSid && (g_scanPhase == ScanPhase::WaitTargetSettle || g_scanPhase == ScanPhase::WaitMerchantReply)) {
            g_scanPhase = ScanPhase::Idle;
            g_scanSid = 0;
            g_scanCloseOp = 0;
            g_scanServerOpenOp = 0;
            g_scanCloseRetrySent = false;
        }
        if (sid == g_selSellSid) g_selSellSid = 0;
        if (sid == g_selBuySid) g_selBuySid = 0;
        if (sid == g_userOpenSid) {
            g_userOpenSid = 0;
            g_userOpenInFlightBuy = false;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
        }
        if (sid == g_userServerOpenSid) { g_userServerOpenOp = 0; g_userServerOpenSid = 0; }
        if (sid == g_pendingUserOpenSid) {
            g_pendingUserOpenSid = 0;
            g_pendingUserOpenStage = PendingUserOpenStage::None;
            g_pendingUserOpenWaitClose = false;
            g_pendingUserOpenCloseOp = 0;
            g_pendingUserOpenCloseRetrySent = false;
            g_pendingUserOpenStartTick = 0;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
        }
        if (sid == g_hoverSid) g_hoverSid = 0;
        auto it = g_merchants.find(sid);
        if (it != g_merchants.end()) {
            bool wasActive = it->second.active;
            it->second.active = false;
            it->second.hasPos = false;
            it->second.posX = 0;
            it->second.posZ = 0;
            it->second.failed = false;
            it->second.failX = 0;
            it->second.failZ = 0;
            it->second.hasFailPos = false;
            it->second.failCount = 0;
            it->second.busyCount = 0;
            it->second.busyStreak = 0;
            it->second.busyTemp = false;
            it->second.busySkip = false;
            it->second.lastBusyTick = 0;
            it->second.triedAltSide = false;
            it->second.sideConfirmed = false;
            it->second.sideFromHint = false;
            if (wasActive) {
                MarkJsonDirty();
                g_viewDirty = true;
                UpdateStatusBar();
            }
        }
    }
    // 42 <compLen:u32> <origLen:u32> <crc:u32> <lzf...> (WIZ_COMPRESS_PACKET)
    else if (pkt[0] == 0x42 && pkt.size() > 13) {
        uint32_t compLen = ReadU32(&pkt[1]);
        uint32_t origLen = ReadU32(&pkt[5]);
        size_t availComp = pkt.size() - 13;
        size_t useComp = (compLen > 0 && compLen <= availComp) ? static_cast<size_t>(compLen) : availComp;
        auto dec = LzfDecompress(&pkt[13], useComp, origLen);
        if (dec.empty() || (origLen > 0 && dec.size() != origLen)) return;
        if (!dec.empty() && dec[0] == 0x0E && dec.size() >= 10) {
            uint16_t mySid = ReadU16(&dec[1]);
            if (mySid != 0) g_mySid = mySid;
            uint8_t nlen = dec[3];
            if (8 + static_cast<size_t>(nlen) <= dec.size()) {
                bool hadPosBefore = g_hasMyPos;
                g_myX = ReadU16(&dec[4 + nlen]);
                g_myZ = ReadU16(&dec[6 + nlen]);
                g_hasMyPos = true;
                SyncEstPosToMyPos(GetTickCount64());
                if (g_tourRecording) {
                    if (ProcessTourRecordSample(g_userTourPoints, g_tourRecHasHeading, g_tourRecLastHeading,
                                                g_tourRecHasPrev, g_tourRecPrevX, g_tourRecPrevZ, g_myX, g_myZ)) {
                        if (g_radarInfoLbl) {
                            wchar_t rmsg[160]{};
                            swprintf_s(rmsg, L"Rota kaydediliyor... %zu nokta (%u, %u)", g_userTourPoints.size(), g_myX, g_myZ);
                            SetWindowTextW(g_radarInfoLbl, rmsg);
                        }
                        if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
                    }
                }
                RequestReevaluateNearbyMerchants(!hadPosBefore);
                UpdateStatusBar();
            }
        } else if (!dec.empty() && dec[0] == 0x16 && dec.size() >= 3) {
            uint16_t cnt = ReadU16(&dec[1]);
            size_t pos = 3;
            for (uint16_t u = 0; u < cnt && pos < dec.size(); ++u) {
                const size_t remaining = dec.size() - pos;
                uint16_t sid = 0, x = 0, z = 0;
                size_t adv = 0;
                std::string uname;
                if (!ParseUserRecordPos(&dec[pos], remaining, sid, x, z, adv, &uname)) break;
                if (sid != 0) {
                    auto& m = g_merchants[sid];
                    bool moved3m = false;
                    if (m.hasPos) {
                        int64_t mdx = static_cast<int64_t>(x) - static_cast<int64_t>(m.posX);
                        int64_t mdz = static_cast<int64_t>(z) - static_cast<int64_t>(m.posZ);
                        moved3m = (mdx * mdx + mdz * mdz) >= static_cast<int64_t>(kFailRetryMoveSq);
                    }
                    if (!m.hasPos || moved3m) { m.failCount = 0; m.busyCount = 0; m.failed = false; m.hasFailPos = false; m.failX = 0; m.failZ = 0; }
                    m.sellerId = sid;
                    if (!uname.empty()) m.sellerName = std::move(uname);
                    m.posX = x;
                    m.posZ = z;
                    m.hasPos = true;
                }
                if (adv == 0 || adv > remaining) break;
                pos += adv;
            }
            RequestReevaluateNearbyMerchants(false);
            UpdateStatusBar();
        }
    }
    // 07 01 / 07 03 / 07 04 <uType> <sid:u16> ... (WIZ_USER_INOUT: player spawn/update position)
    else if (pkt[0] == 0x07 && (pkt[1] == 0x01 || pkt[1] == 0x03 || pkt[1] == 0x04) && pkt.size() >= 34) {
        uint16_t sid = 0, x = 0, z = 0;
        size_t adv = 0;
        std::string uname;
        if (ParseUserRecordPos(&pkt[2], pkt.size() - 2, sid, x, z, adv, &uname) && sid != 0) {
            auto& m = g_merchants[sid];
            bool moved3m = false;
            if (m.hasPos) {
                int64_t mdx = static_cast<int64_t>(x) - static_cast<int64_t>(m.posX);
                int64_t mdz = static_cast<int64_t>(z) - static_cast<int64_t>(m.posZ);
                moved3m = (mdx * mdx + mdz * mdz) >= static_cast<int64_t>(kFailRetryMoveSq);
            }
            if (!m.hasPos || moved3m) { m.failCount = 0; m.busyCount = 0; m.failed = false; m.hasFailPos = false; m.failX = 0; m.failZ = 0; }
            m.sellerId = sid;
            if (!uname.empty()) m.sellerName = std::move(uname);
            m.posX = x;
            m.posZ = z;
            m.hasPos = true;
            if (ShouldQueueMerchant(m) && g_autoFollow) QueueSellerScan(sid);
        }
    }
    // 69 01 <count:u16> [<sid:u16> <flags:u16>]*count
    else if (pkt[0] == 0x69 && pkt[1] == 0x01 && pkt.size() >= 4) {
        uint16_t count = ReadU16(&pkt[2]);
        if (pkt.size() >= 4 + static_cast<size_t>(count) * 4) {
            for (uint16_t i = 0; i < count; ++i) {
                uint16_t sid = ReadU16(&pkt[4 + i * 4]);
                uint16_t flags = ReadU16(&pkt[4 + i * 4 + 2]);
                if (sid == 0) continue;
                bool newBuying = (flags != 0);
                auto& m = g_merchants[sid];
                if (!m.sideConfirmed) {
                    if (m.scanned && m.isBuying != newBuying) {
                        m.scanned = false;
                        m.slots.clear();
                        needRefresh = true;
                    }
                    if (m.isBuying != newBuying) {
                        m.triedAltSide = false;
                    }
                    m.isBuying = newBuying;
                    m.sideFromHint = true;
                }
                m.sellerId = sid;
                m.active = true;
                if (g_autoFollow && ShouldQueueMerchant(m)) {
                    QueueSellerScan(sid);
                }
            }
            UpdateStatusBar();
        }
    }
    // 68 02 <sid:u16> (merchant closed -> reset scanned state so re-open is caught!)
    else if (pkt[0] == 0x68 && pkt[1] == 0x02 && pkt.size() >= 4) {
        uint16_t sid = ReadU16(&pkt[2]);
        if (sid != 0 && (sid == g_navSid || sid == g_walkSid)) {
            if (g_tourPhase == TourPhase::WalkingToOpportunity) StopTour();
            else StopWalking();
            if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Hedef pazar bozuldu/kapandi");
        }
        if (sid == g_scanSid && (g_scanPhase == ScanPhase::WaitTargetSettle || g_scanPhase == ScanPhase::WaitMerchantReply)) {
            g_scanPhase = ScanPhase::Idle;
            g_scanSid = 0;
            g_scanCloseOp = 0;
            g_scanServerOpenOp = 0;
            g_scanCloseRetrySent = false;
        }
        if (sid == g_selSellSid) g_selSellSid = 0;
        if (sid == g_selBuySid) g_selBuySid = 0;
        if (sid == g_userOpenSid) {
            g_userOpenSid = 0;
            g_userOpenInFlightBuy = false;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
        }
        if (sid == g_userServerOpenSid) { g_userServerOpenOp = 0; g_userServerOpenSid = 0; }
        if (sid == g_pendingUserOpenSid) {
            g_pendingUserOpenSid = 0;
            g_pendingUserOpenStage = PendingUserOpenStage::None;
            g_pendingUserOpenWaitClose = false;
            g_pendingUserOpenCloseOp = 0;
            g_pendingUserOpenCloseRetrySent = false;
            g_pendingUserOpenStartTick = 0;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
        }
        if (sid == g_hoverSid) g_hoverSid = 0;
        auto it = g_merchants.find(sid);
        if (it != g_merchants.end()) {
            it->second.active = false;
            it->second.sideConfirmed = false;
            it->second.sideFromHint = false;
            it->second.scanned = false;
            it->second.hasAlert = false;
            it->second.hasOpportunity = false;
            it->second.busySkip = false;
            it->second.busyTemp = false;
            it->second.failed = false;
            it->second.failX = 0;
            it->second.failZ = 0;
            it->second.hasFailPos = false;
            it->second.triedAltSide = false;
            it->second.failCount = 0;
            it->second.busyCount = 0;
            it->second.busyStreak = 0;
            it->second.lastBusyTick = 0;
            it->second.slots.clear();
            MarkJsonDirty();
            needRefresh = true;
        }
    }
    // 68 07 01 00 <len:u16> <banner> <sid:u16> ... (new merchant created nearby)
    else if (pkt[0] == 0x68 && pkt[1] == 0x07 && pkt.size() >= 8 && pkt[2] == 0x01) {
        uint16_t bannerLen = ReadU16(&pkt[4]);
        if (pkt.size() >= 6 + static_cast<size_t>(bannerLen) + 2) {
            uint16_t sid = ReadU16(&pkt[6 + bannerLen]);
            if (sid != 0) {
                uint64_t bh = 14695981039346656037ULL;
                for (uint16_t i = 0; i < bannerLen; ++i) {
                    bh ^= pkt[6 + i];
                    bh *= 1099511628211ULL;
                }
                bh ^= static_cast<uint64_t>(bannerLen) | 0x10000ULL;
                bh *= 1099511628211ULL;
                if (bh == 0) bh = 1;

                auto& m = g_merchants[sid];
                if (!m.hasPos) { m.failCount = 0; m.busyCount = 0; m.failed = false; }
                bool bannerChanged = (m.bannerHash == 0 || m.bannerHash != bh);
                m.bannerHash = bh;
                m.bannerUnchanged = !bannerChanged;
                m.sellerId = sid;
                m.active = true;
                m.isBuying = false;
                m.sideConfirmed = false;
                m.sideFromHint = false;
                m.scanned = false;
                m.hasAlert = false;
                m.hasOpportunity = false;
                m.busySkip = false;
                m.busyTemp = false;
                m.failed = false;
                m.failX = 0;
                m.failZ = 0;
                m.hasFailPos = false;
                m.triedAltSide = false;
                m.failCount = 0;
                m.busyCount = 0;
                m.busyStreak = 0;
                m.lastBusyTick = 0;
                m.slots.clear();
                needRefresh = true;
                if (g_autoFollow && ShouldQueueMerchant(m)) {
                    if (bannerChanged) QueueSellerScanFront(sid);
                    else QueueSellerScan(sid);
                }
                UpdateStatusBar();
            }
        }
    }
    // 68 08 / 68 27 close confirmation and 68 27 <sid:u16> buying merchant closed event
    else if (pkt[0] == 0x68 && (pkt[1] == 0x08 || pkt[1] == 0x27)) {
        bool isCloseConfirmPayload = false;
        bool learnedMySidHere = false;
        if (pkt[1] == 0x08) {
            isCloseConfirmPayload = (pkt.size() == 3 || pkt.size() == 4);
            if (isCloseConfirmPayload && g_scanServerOpenOp == 0x05) {
                g_scanServerOpenOp = 0;
            }
            if (isCloseConfirmPayload && g_userServerOpenOp == 0x05) {
                g_userServerOpenOp = 0;
                g_userServerOpenSid = 0;
            }
        } else if (pkt[1] == 0x27) {
            uint16_t sid27 = (pkt.size() >= 4) ? ReadU16(&pkt[2]) : 0;
            if (pkt.size() == 3 && pkt[2] == 0x01) {
                isCloseConfirmPayload = true;
            } else if (pkt.size() == 4 && sid27 != 0) {
                if (sid27 == 1 || (g_mySid != 0 && sid27 == g_mySid)) {
                    isCloseConfirmPayload = true;
                } else if (g_mySid == 0 &&
                           ((g_scanPhase == ScanPhase::WaitCloseConfirm && g_scanCloseOp == 0x27) ||
                            (g_pendingUserOpenWaitClose && g_pendingUserOpenCloseOp == 0x27))) {
                    auto mit27 = g_merchants.find(sid27);
                    bool isKnownActive = (mit27 != g_merchants.end() && mit27->second.active);
                    if (!isKnownActive) {
                        isCloseConfirmPayload = true;
                        learnedMySidHere = true;
                        if (g_mySidCandidate == sid27) {
                            g_mySid = sid27;
                        } else {
                            g_mySidCandidate = sid27;
                        }
                    }
                }
            }
            if (isCloseConfirmPayload && g_scanServerOpenOp == 0x23) {
                g_scanServerOpenOp = 0;
            }
            if (isCloseConfirmPayload && g_userServerOpenOp == 0x23) {
                g_userServerOpenOp = 0;
                g_userServerOpenSid = 0;
            }
        }
        if (g_pendingUserOpenSid != 0 &&
            g_pendingUserOpenStage == PendingUserOpenStage::WaitCloseOrStopSettle &&
            g_pendingUserOpenWaitClose &&
            isCloseConfirmPayload && pkt[1] == g_pendingUserOpenCloseOp) {
            g_pendingUserOpenWaitClose = false;
            const uint64_t nowClose = GetTickCount64();
            g_pendingUserOpenTick = std::max(nowClose, g_walkStopSettleUntilTick);
            PumpPendingUserOpen(nowClose);
        }
        if (g_scanPhase == ScanPhase::WaitCloseConfirm && g_scanCloseOp != 0 && pkt[1] == g_scanCloseOp &&
            isCloseConfirmPayload) {
            g_scanPhase = ScanPhase::Idle;
            g_scanSid = 0;
            g_scanCloseOp = 0;
            g_scanCloseRetrySent = false;
            g_nextScanReadyTick = GetTickCount64() + NextJitterMs(15, 45);
        }
        // 68 27 <sid:u16> (buying merchant closed -> reset for kur-boz; independent of close-confirm)
        if (!learnedMySidHere && pkt[1] == 0x27 && pkt.size() >= 4) {
            uint16_t sid = ReadU16(&pkt[2]);
            if (sid != 0 && (g_mySid == 0 || sid != g_mySid)) {
                if (sid == g_navSid || sid == g_walkSid) {
                    if (g_tourPhase == TourPhase::WalkingToOpportunity) StopTour();
                    else StopWalking();
                    if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Hedef buy pazari kapandi");
                }
                if (sid == g_scanSid && (g_scanPhase == ScanPhase::WaitTargetSettle || g_scanPhase == ScanPhase::WaitMerchantReply)) {
                    g_scanPhase = ScanPhase::Idle;
                    g_scanSid = 0;
                    g_scanCloseOp = 0;
                    g_scanServerOpenOp = 0;
                    g_scanCloseRetrySent = false;
                }
                if (sid == g_selSellSid) g_selSellSid = 0;
                if (sid == g_selBuySid) g_selBuySid = 0;
                if (sid == g_userOpenSid) {
                    g_userOpenSid = 0;
                    g_userOpenInFlightBuy = false;
                    g_userOpenRetryCount = 0;
                    g_userOpenTriedAlt = false;
                    g_userOpenPostStopPending = false;
                    g_userOpenSentTick = 0;
                }
                if (sid == g_userServerOpenSid) { g_userServerOpenOp = 0; g_userServerOpenSid = 0; }
                if (sid == g_pendingUserOpenSid) {
                    g_pendingUserOpenSid = 0;
                    g_pendingUserOpenStage = PendingUserOpenStage::None;
                    g_pendingUserOpenWaitClose = false;
                    g_pendingUserOpenCloseOp = 0;
                    g_pendingUserOpenCloseRetrySent = false;
                    g_pendingUserOpenStartTick = 0;
                    g_userOpenRetryCount = 0;
                    g_userOpenTriedAlt = false;
                    g_userOpenPostStopPending = false;
                    g_userOpenSentTick = 0;
                }
                if (sid == g_hoverSid) g_hoverSid = 0;
                auto it = g_merchants.find(sid);
                if (it != g_merchants.end()) {
                    it->second.active = false;
                    it->second.sideConfirmed = false;
                    it->second.sideFromHint = false;
                    it->second.scanned = false;
                    it->second.hasAlert = false;
                    it->second.hasOpportunity = false;
                    it->second.busySkip = false;
                    it->second.busyTemp = false;
                    it->second.failed = false;
                    it->second.failX = 0;
                    it->second.failZ = 0;
                    it->second.hasFailPos = false;
                    it->second.triedAltSide = false;
                    it->second.failCount = 0;
                    it->second.busyCount = 0;
                    it->second.busyStreak = 0;
                    it->second.lastBusyTick = 0;
                    it->second.slots.clear();
                    MarkJsonDirty();
                    needRefresh = true;
                }
            }
        }
    }
    // 68 28 <sid:u16> ... (buying merchant created/preview) or 68 31 01 <sid:u32> ...
    else if (pkt[0] == 0x68 && pkt[1] == 0x28 && pkt.size() >= 4) {
        uint16_t sid = ReadU16(&pkt[2]);
        if (sid == 0) return;
        auto& m = g_merchants[sid];
        m.sellerId = sid;
        m.active = true;
        m.isBuying = true;
        m.sideConfirmed = true;
        m.sideFromHint = false;
        m.scanned = false;
        m.bannerUnchanged = false;
        m.hasAlert = false;
        m.hasOpportunity = false;
        m.busySkip = false;
        m.busyTemp = false;
        m.failed = false;
        m.failX = 0;
        m.failZ = 0;
        m.hasFailPos = false;
        m.triedAltSide = false;
        m.failCount = 0;
        m.busyCount = 0;
        m.busyStreak = 0;
        m.lastBusyTick = 0;
        m.slots.clear();
        needRefresh = true;
        if (g_autoFollow && ShouldQueueMerchant(m)) QueueSellerScan(sid);
        UpdateStatusBar();
    } else if (pkt[0] == 0x68 && pkt[1] == 0x31 && pkt.size() >= 7 && pkt[2] == 0x01) {
        uint16_t sid = static_cast<uint16_t>(ReadU32(&pkt[3]) & 0xFFFF);
        if (sid == 0) return;
        auto& m = g_merchants[sid];
        m.sellerId = sid;
        m.active = true;
        if (g_autoFollow && ShouldQueueMerchant(m)) QueueSellerScan(sid);
    }
    // EE 23 01 <sid:u16> (KO4FUN private buying merchant indicator)
    else if (pkt[0] == 0xEE && pkt.size() >= 5 && pkt[1] == 0x23 && pkt[2] == 0x01) {
        uint16_t sid = ReadU16(&pkt[3]);
        if (sid != 0) {
            auto& m = g_merchants[sid];
            if (!m.hasPos) { m.failCount = 0; m.busyCount = 0; m.failed = false; }
            m.sellerId = sid;
            m.active = true;
            if (!m.sideConfirmed) {
                m.isBuying = true;
                m.sideFromHint = true;
            }
            if (g_autoFollow && ShouldQueueMerchant(m)) QueueSellerScan(sid);
            UpdateStatusBar();
        }
    }
    // 68 05: 01 00 <sid:u16> + 12 * 17-byte slots (210 bytes)
    // 68 23: 01 <sid:u16> + 12 * 12-byte slots (149 bytes)
    else if (pkt[0] == 0x68 &&
             ((pkt[1] == 0x05 && pkt.size() >= 6 + 12 * 17 && pkt[2] == 0x01) ||
              (pkt[1] == 0x23 && pkt.size() >= 5 + 12 * 12 && pkt[2] == 0x01))) {
        bool isBuyPkt = (pkt[1] == 0x23);
        uint16_t sid = isBuyPkt ? ReadU16(&pkt[3]) : ReadU16(&pkt[4]);
        if (sid == 0) return;
        size_t baseOff = isBuyPkt ? 5 : 6;
        size_t stride = isBuyPkt ? 12 : 17;

        auto& m = g_merchants[sid];
        LogScanDiagReply(sid, pkt[1], pkt[2], &m, m.sideFromHint, m.triedAltSide);
        m.sellerId = sid;
        m.active = true;
        m.isBuying = isBuyPkt;
        m.sideConfirmed = true;
        m.sideFromHint = false;
        m.failed = false;
        m.failX = 0;
        m.failZ = 0;
        m.hasFailPos = false;
        m.busySkip = false;
        m.busyTemp = false;
        m.triedAltSide = false;
        m.failCount = 0;
        m.busyCount = 0;
        m.busyStreak = 0;
        m.lastBusyTick = 0;

        std::vector<MerchantSlot> newSlots(12);
        uint64_t h = 14695981039346656037ULL;
        for (int slot = 0; slot < 12; ++slot) {
            const uint8_t* s = &pkt[baseOff + slot * stride];
            newSlots[slot].itemId = ReadU32(s);
            newSlots[slot].count = ReadU16(s + 4);
            newSlots[slot].durability = ReadU16(s + 6);
            newSlots[slot].price = ReadU32(s + 8);
            for (size_t k = 0; k < stride; ++k) {
                h ^= s[k];
                h *= 1099511628211ULL;
            }
        }

        bool hadAlert = m.hasAlert;
        uint64_t prevHash = m.lastHash;
        if (m.lastHash != 0 && m.lastHash != h) {
            m.status = isBuyPkt ? "BUY-YENILENDI" : "YENILENDI";
        } else if (m.lastHash == 0) {
            m.status = isBuyPkt ? "BUY-YENI" : "YENI";
        } else {
            m.status = isBuyPkt ? "BUY-TARANDI" : "TARANDI";
        }
        m.lastHash = h;
        m.scanned = true;
        m.bannerUnchanged = false;
        m.scannedTick = GetTickCount64();
        g_consecTimeouts = 0;
        g_scanBackoffUntilTick = 0;
        m.hasAlert = (hadAlert && h == prevHash);
        m.updatedAt = NowTimestamp();
        m.slots = std::move(newSlots);
        CheckMerchantAlerts(m);
        if (g_searchEdit) {
            wchar_t sw[128]{};
            GetWindowTextW(g_searchEdit, sw, 128);
            std::string sl = WideToUtf8(sw);
            for (char& c : sl) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            if (sl.empty()) {
                m.searchHit = false;
            } else {
                bool hit = false;
                char sidBuf[16]{};
                snprintf(sidBuf, sizeof(sidBuf), "0x%04x", sid);
                if (std::string(sidBuf).find(sl) != std::string::npos) hit = true;
                if (!hit && !m.sellerName.empty()) {
                    std::string sn = m.sellerName;
                    for (char& c : sn) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                    if (sn.find(sl) != std::string::npos) hit = true;
                }
                if (!hit) {
                    for (const auto& s : m.slots) {
                        if (s.itemId == 0 || s.count == 0) continue;
                        std::string nm = ResolveItemName(s.itemId);
                        for (char& c : nm) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                        if (nm.find(sl) != std::string::npos) { hit = true; break; }
                    }
                }
                m.searchHit = hit;
            }
        }
        RecordHistorySlots(sid, isBuyPkt, m.slots);
        MarkJsonDirty();
        needRefresh = true;

        // Only auto-close if this reply belongs to an active background scan; leave user-opened / manual merchants open
        if (g_scanPhase == ScanPhase::WaitMerchantReply && sid == g_scanSid) {
            SendPipeHex(isBuyPkt ? "68 27" : "68 08");
            g_scanServerOpenOp = isBuyPkt ? 0x23 : 0x05;
            g_userServerOpenOp = 0;
            g_userServerOpenSid = 0;
            g_scanCloseOp = isBuyPkt ? 0x27 : 0x08;
            g_scanCloseRetrySent = false;
            g_scanPhase = ScanPhase::WaitCloseConfirm;
            g_scanCloseDelayMs = isBuyPkt ? NextJitterMs(650, 750) : NextJitterMs(380, 460);
            g_scanStepTick = GetTickCount64();
            g_scanSid = 0;
        } else if (!g_scanPaused && g_scanPhase == ScanPhase::WaitCloseConfirm && g_userOpenSid == 0 && g_pendingUserOpenSid == 0) {
            SendPipeHex(isBuyPkt ? "68 27" : "68 08");
            g_scanServerOpenOp = isBuyPkt ? 0x23 : 0x05;
            g_userServerOpenOp = 0;
            g_userServerOpenSid = 0;
            g_scanCloseOp = isBuyPkt ? 0x27 : 0x08;
            g_scanCloseRetrySent = false;
            g_scanCloseDelayMs = isBuyPkt ? NextJitterMs(650, 750) : NextJitterMs(380, 460);
            g_scanStepTick = GetTickCount64();
            g_scanSid = 0;
        } else if (g_userOpenSid == sid) {
            g_userServerOpenOp = isBuyPkt ? 0x23 : 0x05;
            g_userServerOpenSid = sid;
            g_userOpenSid = 0;
            g_userOpenInFlightBuy = false;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
        } else if (g_pendingUserOpenSid != 0 && g_pendingUserOpenWaitClose) {
            const uint64_t nowLate01 = GetTickCount64();
            const uint8_t lateCloseOp = isBuyPkt ? 0x27 : 0x08;
            SendPipeHex(isBuyPkt ? "68 27" : "68 08");
            g_pendingUserOpenCloseOp = lateCloseOp;
            g_pendingUserOpenCloseRetrySent = false;
            g_pendingUserOpenStartTick = nowLate01;
            const uint64_t waitMs = isBuyPkt ? 750ULL : 480ULL;
            if (g_pendingUserOpenTick < nowLate01 + waitMs) {
                g_pendingUserOpenTick = nowLate01 + waitMs;
            }
        }
    }
    // 68 05 / 68 23 <non-01> (3-byte 68 23 00, 4-byte 68 05 00 00, 4-byte 68 05 F9 FF, 68 23 07 busy)
    else if (pkt[0] == 0x68 && (pkt[1] == 0x05 || pkt[1] == 0x23) && pkt.size() >= 3 && pkt[2] != 0x01) {
        const uint64_t nowFail = GetTickCount64();
        bool isBusyReply = (pkt[2] == 0xF9) || (pkt[1] == 0x23 && pkt[2] == 0x07);
        bool forceCloseOpenPrev = isBusyReply && g_scanPhase == ScanPhase::WaitMerchantReply &&
                                  g_scanServerOpenOp != 0 && g_scanServerOpenOp != pkt[1];
        if (isBusyReply && g_scanPhase == ScanPhase::WaitMerchantReply) {
            if (forceCloseOpenPrev) {
                SendPipeHex("68 08");
                SendPipeHex("68 27");
            } else {
                SendPipeHex(pkt[1] == 0x23 ? "68 27" : "68 08");
            }
        }
        if (g_userOpenSid != 0 && g_pendingUserOpenSid == 0 && g_scanPhase != ScanPhase::WaitMerchantReply) {
            const uint16_t uSid = g_userOpenSid;
            auto uit = g_merchants.find(uSid);
            LogScanDiagReply(uSid, pkt[1], pkt[2],
                (uit != g_merchants.end()) ? &uit->second : nullptr,
                (uit != g_merchants.end()) ? uit->second.sideFromHint : false,
                (uit != g_merchants.end()) ? uit->second.triedAltSide : false);
            const bool postStopArmed = (g_userOpenPostStopPending &&
                g_userOpenSentTick != 0 && nowFail >= g_userOpenSentTick &&
                (nowFail - g_userOpenSentTick) < 1500ULL);
            g_userOpenPostStopPending = false;
            bool scheduledUserRetry = false;
            if (!isBusyReply && uit != g_merchants.end() && uit->second.active && g_userOpenRetryCount < 2) {
                const bool postStopWindow = postStopArmed ||
                    (g_lastWalkStopTick != 0 && nowFail >= g_lastWalkStopTick && (nowFail - g_lastWalkStopTick) < 350ULL) ||
                    (g_walkStopSettleUntilTick != 0 && nowFail < g_walkStopSettleUntilTick + 140ULL);
                if (postStopWindow && g_userOpenRetryCount == 0 && !g_userOpenTriedAlt) {
                    ++g_userOpenRetryCount;
                    g_userOpenSid = 0;
                    g_userOpenInFlightBuy = false;
                    g_pendingUserOpenSid = uSid;
                    g_pendingUserOpenBuy = (pkt[1] == 0x23);
                    g_pendingUserOpenWaitClose = false;
                    g_pendingUserOpenCloseOp = 0;
                    g_pendingUserOpenCloseRetrySent = false;
                    g_pendingUserOpenStartTick = nowFail;
                    g_pendingUserOpenStage = PendingUserOpenStage::WaitCloseOrStopSettle;
                    g_pendingUserOpenTick = std::max(nowFail + 90ULL, g_walkStopSettleUntilTick);
                    scheduledUserRetry = true;
                } else if (!uit->second.sideConfirmed && !g_userOpenTriedAlt) {
                    g_userOpenTriedAlt = true;
                    ++g_userOpenRetryCount;
                    g_userOpenSid = 0;
                    g_userOpenInFlightBuy = false;
                    g_pendingUserOpenSid = uSid;
                    g_pendingUserOpenBuy = (pkt[1] != 0x23);
                    g_pendingUserOpenWaitClose = false;
                    g_pendingUserOpenCloseOp = 0;
                    g_pendingUserOpenCloseRetrySent = false;
                    g_pendingUserOpenStartTick = nowFail;
                    g_pendingUserOpenStage = PendingUserOpenStage::WaitCloseOrStopSettle;
                    g_pendingUserOpenTick = nowFail + 40ULL;
                    scheduledUserRetry = true;
                }
            }
            if (!scheduledUserRetry) {
                g_userOpenSid = 0;
                g_userOpenInFlightBuy = false;
                g_userOpenRetryCount = 0;
                g_userOpenTriedAlt = false;
                g_userOpenPostStopPending = false;
                g_userOpenSentTick = 0;
                if (g_radarInfoLbl) {
                    SetWindowTextW(g_radarInfoLbl, isBusyReply
                        ? L"Pazar acilamadi: Satici su an mesgul (F9 FF)"
                        : L"Pazar acilamadi: Menzil disi veya kapali");
                }
            }
        }
        if (g_scanPhase == ScanPhase::WaitMerchantReply && g_scanSid != 0) {
            g_consecTimeouts = 0;
            g_scanBackoffUntilTick = 0;
            uint16_t failSid = g_scanSid;
            auto mit = g_merchants.find(failSid);
            bool diagHint = (mit != g_merchants.end()) ? mit->second.sideFromHint : false;
            bool diagAlt = (mit != g_merchants.end()) ? mit->second.triedAltSide : false;
            LogScanDiagReply(failSid, pkt[1], pkt[2], (mit != g_merchants.end()) ? &mit->second : nullptr, diagHint, diagAlt);
            bool requeueAlt = false;
            bool requeueBusyOpenPrev = false;
            const bool movingTransient00 = (!isBusyReply &&
                (g_keyWDown ||
                 (g_walkLast06Moving && g_lastPosPacketTick != 0 && nowFail >= g_lastPosPacketTick && (nowFail - g_lastPosPacketTick < 1800ULL)) ||
                 (g_lastWalkStopTick != 0 && nowFail >= g_lastWalkStopTick && (nowFail - g_lastWalkStopTick < 250ULL)) ||
                 (g_walkStopSettleUntilTick != 0 && nowFail < g_walkStopSettleUntilTick + 100ULL)));
            if (mit != g_merchants.end()) {
                bool inRange = (!g_hasMyPos ||
                    (mit->second.hasPos && SellerDistSq(mit->second) <= g_maxScanDistSq && SellerEstDistSq(mit->second) <= g_maxScanDistSq));
                if (isBusyReply) {
                    if (mit->second.triedAltSide) {
                        mit->second.isBuying = !mit->second.isBuying;
                        mit->second.triedAltSide = false;
                    }
                    if (!forceCloseOpenPrev) {
                        if (mit->second.busyCount < 255) mit->second.busyCount++;
                        if (mit->second.busyStreak < 255) mit->second.busyStreak++;
                        uint64_t busyNow = nowFail;
                        mit->second.lastFailTick = busyNow;
                        mit->second.lastBusyTick = busyNow;
                        mit->second.busyTemp = true;
                        mit->second.failed = false;
                        if (mit->second.busyCount >= 3) {
                            mit->second.busySkip = true;
                        }
                    } else {
                        mit->second.failed = false;
                        mit->second.busyTemp = false;
                        requeueBusyOpenPrev = true;
                    }
                } else if (!inRange || movingTransient00) {
                    mit->second.failed = false;
                    mit->second.busyTemp = false;
                } else if (!mit->second.triedAltSide && !mit->second.sideConfirmed) {
                    // Try opposite side (Buy<->Sell) once only if side was not already confirmed
                    mit->second.triedAltSide = true;
                    mit->second.isBuying = !mit->second.isBuying;
                    mit->second.failed = false;
                    mit->second.busyTemp = false;
                    requeueAlt = true;
                } else {
                    if (mit->second.triedAltSide) {
                        mit->second.isBuying = !mit->second.isBuying;
                        mit->second.triedAltSide = false;
                    }
                    mit->second.failCount++;
                    mit->second.lastFailTick = nowFail;
                    mit->second.failX = g_myX;
                    mit->second.failZ = g_myZ;
                    mit->second.hasFailPos = g_hasMyPos;
                    mit->second.busyTemp = false;
                    mit->second.failed = true;
                }
            }
            if (isBusyReply) {
                uint8_t closeTargetOp = forceCloseOpenPrev ? g_scanServerOpenOp : pkt[1];
                g_scanCloseOp = (closeTargetOp == 0x23) ? 0x27 : 0x08;
                g_scanCloseRetrySent = false;
                g_scanPhase = ScanPhase::WaitCloseConfirm;
                g_scanCloseDelayMs = (g_scanCloseOp == 0x27 && g_scanServerOpenOp == 0x23)
                    ? NextJitterMs(650, 750)
                    : NextJitterMs(220, 280);
                g_scanStepTick = GetTickCount64();
            } else {
                g_scanCloseOp = 0;
                g_scanPhase = ScanPhase::Idle;
                g_nextScanReadyTick = GetTickCount64() + NextJitterMs(15, 45);
            }
            g_scanSid = 0;
            if (requeueBusyOpenPrev) QueueSellerScan(failSid);
            else if (requeueAlt && (g_autoFollow || g_tourPhase != TourPhase::Off)) QueueSellerScan(failSid);
            UpdateStatusBar();
        }
    }

    if (needRefresh) {
        g_viewDirty = true;
    }
}

void ProcessPipeRxBytes(const char* data, DWORD len, std::string& rxBuf) {
    constexpr size_t kMaxRxBufBytes = 1024u * 1024u;
    const size_t incoming = static_cast<size_t>(len);
    if (incoming > kMaxRxBufBytes || rxBuf.size() > kMaxRxBufBytes - incoming) {
        const size_t prevSize = rxBuf.size();
        const uint64_t ovCount = g_pipeRxOverflowCount.fetch_add(1, std::memory_order_relaxed) + 1;
        char dline[160]{};
        snprintf(dline, sizeof(dline), "%llu PIPE_RX_OVERFLOW count=%llu prevBuf=%zu incoming=%zu\n",
            static_cast<unsigned long long>(GetTickCount64()),
            static_cast<unsigned long long>(ovCount),
            prevSize, incoming);
        EnqueueDiagLine(dline);
        rxBuf.clear();
        if (incoming > kMaxRxBufBytes) return;
    }
    rxBuf.append(data, len);
    size_t start = 0;
    size_t nl = 0;
    HWND targetHwnd = g_pipeTargetHwnd.load(std::memory_order_acquire);
    while ((nl = rxBuf.find('\n', start)) != std::string::npos) {
        size_t lineLen = nl - start;
        if (lineLen > 0 && rxBuf[start + lineLen - 1] == '\r') --lineLen;
        if (lineLen >= 4 && _strnicmp(rxBuf.data() + start, "EVT|", 4) == 0 && targetHwnd) {
            auto* copy = new std::string(rxBuf.data() + start + 4, lineLen - 4);
            if (!PostMessageW(targetHwnd, WM_PIPE_EVENT, 0, reinterpret_cast<LPARAM>(copy))) {
                delete copy;
            }
        }
        start = nl + 1;
    }
    if (start > 0) rxBuf.erase(0, start);
}

DWORD WINAPI PipeClientThread(LPVOID) {
    if (!g_pipeStopEvent || !g_pipeSendEvent) return 0;
    std::string rxBuf;
    while (!g_stopPipe.load()) {
        HANDLE hPipe = CreateFileW(
            g_pipeName,
            GENERIC_READ | GENERIC_WRITE,
            0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (hPipe == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_BUSY) {
                if (!WaitNamedPipeW(g_pipeName, 250)) {
                    if (g_pipeStopEvent && WaitForSingleObject(g_pipeStopEvent, 50) == WAIT_OBJECT_0) break;
                }
                if (g_pipeStopEvent && WaitForSingleObject(g_pipeStopEvent, 0) == WAIT_OBJECT_0) break;
                continue;
            }
            g_lastPipeError.store(err);
            g_pipeConnected.store(false);
            if (HWND targetHwnd = g_pipeTargetHwnd.load(std::memory_order_acquire)) {
                PostMessageW(targetHwnd, WM_PIPE_STATUS, 0, 0);
            }
            if (g_pipeStopEvent) {
                if (WaitForSingleObject(g_pipeStopEvent, 350) == WAIT_OBJECT_0) break;
            } else {
                Sleep(350);
            }
            continue;
        }

        HANDLE readEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE writeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!readEvent || !writeEvent) {
            if (readEvent) CloseHandle(readEvent);
            if (writeEvent) CloseHandle(writeEvent);
            CloseHandle(hPipe);
            break;
        }

        g_lastPipeError.store(0);
        AcquireSRWLockExclusive(&g_pipeSendLock);
        g_pipeSendQueue.clear();
        ReleaseSRWLockExclusive(&g_pipeSendLock);
        if (g_pipeSendEvent) ResetEvent(g_pipeSendEvent);
        g_pipeConnected.store(true);
        if (HWND targetHwnd = g_pipeTargetHwnd.load(std::memory_order_acquire)) {
            PostMessageW(targetHwnd, WM_PIPE_STATUS, 1, 0);
        }
        rxBuf.clear();

        OVERLAPPED ovRead{};
        char tmp[4096]{};
        bool readPending = false;
        bool disconnected = false;

        while (!g_stopPipe.load() && !disconnected) {
            // Drain outgoing commands
            std::deque<std::string> outBatch;
            AcquireSRWLockExclusive(&g_pipeSendLock);
            outBatch.swap(g_pipeSendQueue);
            ReleaseSRWLockExclusive(&g_pipeSendLock);

            for (const auto& cmd : outBatch) {
                OVERLAPPED ovWrite{};
                ovWrite.hEvent = writeEvent;
                ResetEvent(writeEvent);
                DWORD written = 0;
                BOOL wOk = WriteFile(hPipe, cmd.data(), static_cast<DWORD>(cmd.size()), &written, &ovWrite);
                if (!wOk) {
                    DWORD wErr = GetLastError();
                    if (wErr != ERROR_IO_PENDING) {
                        disconnected = true;
                        break;
                    }
                    HANDLE wWait[2] = { g_pipeStopEvent, writeEvent };
                    DWORD waitCount = g_pipeStopEvent ? 2u : 1u;
                    DWORD wr = g_pipeStopEvent
                        ? WaitForMultipleObjects(waitCount, wWait, FALSE, INFINITE)
                        : WaitForSingleObject(writeEvent, INFINITE);
                    DWORD expectedWriteSignaled = g_pipeStopEvent ? (WAIT_OBJECT_0 + 1) : WAIT_OBJECT_0;
                    if (wr != expectedWriteSignaled) {
                        CancelIoEx(hPipe, &ovWrite);
                        DWORD dummy = 0;
                        GetOverlappedResult(hPipe, &ovWrite, &dummy, TRUE);
                        disconnected = true;
                        break;
                    }
                    if (!GetOverlappedResult(hPipe, &ovWrite, &written, FALSE) || written != cmd.size()) {
                        if (GetLastError() == ERROR_IO_INCOMPLETE) {
                            CancelIoEx(hPipe, &ovWrite);
                            DWORD dummy = 0;
                            GetOverlappedResult(hPipe, &ovWrite, &dummy, TRUE);
                        }
                        disconnected = true;
                        break;
                    }
                } else if (written != cmd.size()) {
                    disconnected = true;
                    break;
                }
            }
            if (disconnected || g_stopPipe.load()) break;

            // Issue overlapped ReadFile until ERROR_IO_PENDING (cap sync reads so writes aren't starved)
            int syncReads = 0;
            while (!readPending && !g_stopPipe.load() && syncReads < 16) {
                ++syncReads;
                ResetEvent(readEvent);
                ZeroMemory(&ovRead, sizeof(ovRead));
                ovRead.hEvent = readEvent;
                DWORD got = 0;
                BOOL rOk = ReadFile(hPipe, tmp, sizeof(tmp), &got, &ovRead);
                if (rOk) {
                    if (got == 0) {
                        disconnected = true;
                        break;
                    }
                    ProcessPipeRxBytes(tmp, got, rxBuf);
                } else {
                    DWORD rErr = GetLastError();
                    if (rErr == ERROR_IO_PENDING) {
                        readPending = true;
                    } else {
                        disconnected = true;
                        break;
                    }
                }
            }
            if (disconnected || g_stopPipe.load()) break;

            // If new sends arrived while we were reading, loop immediately to drain them
            bool hasPendingSend = false;
            AcquireSRWLockShared(&g_pipeSendLock);
            hasPendingSend = !g_pipeSendQueue.empty();
            ReleaseSRWLockShared(&g_pipeSendLock);
            if (hasPendingSend) continue;

            HANDLE waitHandles[3] = { g_pipeStopEvent, readEvent, g_pipeSendEvent };
            DWORD waitRes = WaitForMultipleObjects(3, waitHandles, FALSE, INFINITE);
            if (waitRes == WAIT_OBJECT_0) {
                break;
            } else if (waitRes == WAIT_OBJECT_0 + 1) {
                DWORD got = 0;
                if (!GetOverlappedResult(hPipe, &ovRead, &got, FALSE) || got == 0) {
                    disconnected = true;
                    readPending = false;
                    break;
                }
                readPending = false;
                ProcessPipeRxBytes(tmp, got, rxBuf);
            } else if (waitRes == WAIT_OBJECT_0 + 2) {
                // sendEvent signaled -> top of loop will drain g_pipeSendQueue
            } else {
                break;
            }
        }

        if (readPending) {
            CancelIoEx(hPipe, &ovRead);
            DWORD dummy = 0;
            GetOverlappedResult(hPipe, &ovRead, &dummy, TRUE);
        }
        CloseHandle(readEvent);
        CloseHandle(writeEvent);
        CloseHandle(hPipe);
        g_pipeConnected.store(false);
        if (HWND targetHwnd = g_pipeTargetHwnd.load(std::memory_order_acquire)) {
            PostMessageW(targetHwnd, WM_PIPE_STATUS, 0, 0);
        }
    }
    return 0;
}

void LayoutControls(int w, int h) {
    int pad = 8;
    int topH = 26;
    // Single clean toolbar row: Search, Pause/Start, Walk/Open Seller & Buyer, Reset, Map toggle
    MoveWindow(g_searchEdit, pad,       pad, 176, topH, TRUE);
    MoveWindow(g_btnPause,   pad + 182, pad, 130, topH, TRUE);
    MoveWindow(g_btnWalk,    pad + 318, pad, 86,  topH, TRUE);
    MoveWindow(g_btnOpenMkt, pad + 408, pad, 74,  topH, TRUE);
    MoveWindow(g_btnWalkBuy, pad + 486, pad, 84,  topH, TRUE);
    MoveWindow(g_btnOpenBuy, pad + 574, pad, 72,  topH, TRUE);
    MoveWindow(g_btnReset,   pad + 650, pad, 84,  topH, TRUE);
    MoveWindow(g_chkRadar,   pad + 740, pad, 64,  topH, TRUE);
    MoveWindow(g_btnTour,    pad + 808, pad, 122, topH, TRUE);
    ShowWindow(g_btnTour, SW_SHOW);

    // Hide secondary/clutter controls (defaults stay active in background)
    ShowWindow(g_maxPriceEdit, SW_HIDE);
    ShowWindow(g_btnShowAll, SW_HIDE);
    ShowWindow(g_chkAuto, SW_HIDE);
    ShowWindow(g_chkBuy, SW_HIDE);
    ShowWindow(g_chkMenissah, SW_HIDE);
    ShowWindow(g_cmbSort, SW_HIDE);
    ShowWindow(g_cmbRadar, SW_HIDE);
    ShowWindow(g_btnScanAll, SW_HIDE);
    ShowWindow(g_btnSaveJson, SW_HIDE);
    ShowWindow(g_chkOnlyProfit, SW_HIDE);
    ShowWindow(g_chkAlert, SW_HIDE);

    RECT sbRect{};
    SendMessageW(g_statusBar, WM_SIZE, 0, 0);
    GetWindowRect(g_statusBar, &sbRect);
    int sbH = sbRect.bottom - sbRect.top;

    int tabY = pad + topH + 6;
    int tabH = 26;
    MoveWindow(g_tabCtrl, pad, tabY, (w > 2 * pad ? w - 2 * pad : 100), tabH, TRUE);

    int lvY = tabY + tabH + 4;
    int lvH = std::max(40, h - lvY - sbH);

    int radarW = (g_showRadar && w >= 950) ? 320 : 0;
    int lvW = (radarW > 0) ? (w - radarW - pad) : w;
    if (lvW < 100) lvW = 100;
    if (g_activeTab <= 1) {
        MoveWindow(g_listView, 0, lvY, lvW, lvH, TRUE);
        ShowWindow(g_listView, SW_SHOW);
        ShowWindow(g_arbListView, SW_HIDE);
        if (g_misListView) ShowWindow(g_misListView, SW_HIDE);
        if (g_btnMisSave) ShowWindow(g_btnMisSave, SW_HIDE);
        if (g_btnMisHideGrp) ShowWindow(g_btnMisHideGrp, SW_HIDE);
        if (g_btnMisClrIgn) ShowWindow(g_btnMisClrIgn, SW_HIDE);
        if (g_lblMisSlot) ShowWindow(g_lblMisSlot, SW_HIDE);
        ShowWindow(g_arbSummaryLbl, SW_HIDE);
        ShowWindow(g_chkOnlyProfit, SW_HIDE);
        EnableWindow(g_btnWalkBuy, (g_activeTab == 1) ? TRUE : FALSE);
        EnableWindow(g_btnOpenBuy, (g_activeTab == 1) ? TRUE : FALSE);
    } else if (g_activeTab == 2) {
        int sumH = 22;
        if (lvW > 8) MoveWindow(g_arbSummaryLbl, 4, lvY + 2, lvW - 8, sumH, TRUE);
        if (lvW > 0) MoveWindow(g_arbListView, 0, lvY + sumH + 4, lvW, lvH - sumH - 4, TRUE);
        ShowWindow(g_arbSummaryLbl, SW_SHOW);
        ShowWindow(g_arbListView, SW_SHOW);
        if (g_misListView) ShowWindow(g_misListView, SW_HIDE);
        if (g_btnMisSave) ShowWindow(g_btnMisSave, SW_HIDE);
        if (g_btnMisHideGrp) ShowWindow(g_btnMisHideGrp, SW_HIDE);
        if (g_btnMisClrIgn) ShowWindow(g_btnMisClrIgn, SW_HIDE);
        if (g_lblMisSlot) ShowWindow(g_lblMisSlot, SW_HIDE);
        ShowWindow(g_chkOnlyProfit, SW_HIDE);
        ShowWindow(g_listView, SW_HIDE);
        EnableWindow(g_btnWalkBuy, TRUE);
        EnableWindow(g_btnOpenBuy, TRUE);
    } else {
        int headerH = 50;
        if (g_btnMisSave) {
            MoveWindow(g_btnMisSave, 4, lvY + 2, 132, 24, TRUE);
            ShowWindow(g_btnMisSave, SW_SHOW);
        }
        if (g_btnMisHideGrp) {
            MoveWindow(g_btnMisHideGrp, 140, lvY + 2, 96, 24, TRUE);
            ShowWindow(g_btnMisHideGrp, SW_SHOW);
        }
        if (g_btnMisClrIgn) {
            MoveWindow(g_btnMisClrIgn, 240, lvY + 2, 88, 24, TRUE);
            ShowWindow(g_btnMisClrIgn, SW_SHOW);
        }
        if (g_lblMisSlot) {
            int lblW = (lvW > 338) ? (lvW - 338) : 0;
            if (lblW >= 40) {
                MoveWindow(g_lblMisSlot, 334, lvY + 4, lblW, 20, TRUE);
                ShowWindow(g_lblMisSlot, SW_SHOW);
            } else {
                ShowWindow(g_lblMisSlot, SW_HIDE);
            }
        }
        MoveWindow(g_arbSummaryLbl, 4, lvY + 28, (lvW > 8 ? lvW - 8 : 100), 20, TRUE);
        if (g_misListView) MoveWindow(g_misListView, 0, lvY + headerH, lvW, (lvH > headerH ? lvH - headerH : 60), TRUE);
        ShowWindow(g_arbSummaryLbl, SW_SHOW);
        if (g_misListView) ShowWindow(g_misListView, SW_SHOW);
        ShowWindow(g_arbListView, SW_HIDE);
        ShowWindow(g_chkOnlyProfit, SW_HIDE);
        ShowWindow(g_listView, SW_HIDE);
        EnableWindow(g_btnWalkBuy, FALSE);
        EnableWindow(g_btnOpenBuy, FALSE);
    }
    if (radarW > 0) {
        int rx = lvW + pad;
        int rBtnW = radarW - pad;
        int btnH = 24;
        int gap = 4;
        int w1 = 72;
        int w2 = 82;
        int w3 = 72;
        int w4 = rBtnW - w1 - w2 - w3 - gap * 3;
        if (g_btnTourAdd) {
            MoveWindow(g_btnTourAdd, rx, lvY, w1, btnH, TRUE);
            ShowWindow(g_btnTourAdd, SW_SHOW);
        }
        if (g_btnTourRec) {
            MoveWindow(g_btnTourRec, rx + w1 + gap, lvY, w2, btnH, TRUE);
            ShowWindow(g_btnTourRec, SW_SHOW);
        }
        if (g_btnTourAuto) {
            MoveWindow(g_btnTourAuto, rx + w1 + w2 + gap * 2, lvY, w3, btnH, TRUE);
            ShowWindow(g_btnTourAuto, SW_SHOW);
        }
        if (g_btnTourClear) {
            MoveWindow(g_btnTourClear, rx + w1 + w2 + w3 + gap * 3, lvY, w4, btnH, TRUE);
            ShowWindow(g_btnTourClear, SW_SHOW);
        }
        int infoH = 44;
        int rTop = lvY + btnH + 4;
        int rH = lvH - btnH - 4 - infoH - 4;
        if (rH < 40) rH = 40;
        MoveWindow(g_radarHwnd, rx, rTop, rBtnW, rH, TRUE);
        MoveWindow(g_radarInfoLbl, rx, rTop + rH + 4, rBtnW, infoH, TRUE);
        ShowWindow(g_radarHwnd, SW_SHOW);
        ShowWindow(g_radarInfoLbl, SW_SHOW);
        InvalidateRect(g_radarHwnd, nullptr, FALSE);
    } else {
        if (g_btnTourAdd) ShowWindow(g_btnTourAdd, SW_HIDE);
        if (g_btnTourRec) ShowWindow(g_btnTourRec, SW_HIDE);
        if (g_btnTourAuto) ShowWindow(g_btnTourAuto, SW_HIDE);
        if (g_btnTourClear) ShowWindow(g_btnTourClear, SW_HIDE);
        ShowWindow(g_radarHwnd, SW_HIDE);
        ShowWindow(g_radarInfoLbl, SW_HIDE);
    }
}

struct RadarGdiCache {
    HDC memDC = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    int w = 0;
    int h = 0;
    HBRUSH bgBrush = nullptr;
    HPEN gridPen = nullptr;
    HPEN rngPen = nullptr;
    HPEN plPen = nullptr;

    bool Ensure(HDC hdc, int cw, int ch) {
        if (!bgBrush) bgBrush = CreateSolidBrush(RGB(18, 22, 30));
        if (!gridPen) gridPen = CreatePen(PS_SOLID, 1, RGB(30, 36, 48));
        if (!rngPen) rngPen = CreatePen(PS_DASH, 1, RGB(50, 110, 175));
        if (!plPen) plPen = CreatePen(PS_SOLID, 2, RGB(80, 210, 255));
        if (memDC && bmp && w == cw && h == ch) return true;
        if (memDC && oldBmp) {
            SelectObject(memDC, oldBmp);
            oldBmp = nullptr;
        }
        if (bmp) { DeleteObject(bmp); bmp = nullptr; }
        if (!memDC) memDC = CreateCompatibleDC(hdc);
        if (!memDC) return false;
        bmp = CreateCompatibleBitmap(hdc, cw, ch);
        if (!bmp) return false;
        oldBmp = SelectObject(memDC, bmp);
        w = cw;
        h = ch;
        return true;
    }

    void Release() {
        if (memDC && oldBmp) { SelectObject(memDC, oldBmp); oldBmp = nullptr; }
        if (bmp) { DeleteObject(bmp); bmp = nullptr; }
        if (memDC) { DeleteDC(memDC); memDC = nullptr; }
        if (bgBrush) { DeleteObject(bgBrush); bgBrush = nullptr; }
        if (gridPen) { DeleteObject(gridPen); gridPen = nullptr; }
        if (rngPen) { DeleteObject(rngPen); rngPen = nullptr; }
        if (plPen) { DeleteObject(plPen); plPen = nullptr; }
        w = 0;
        h = 0;
    }
};
RadarGdiCache g_radarGdi;

LRESULT CALLBACK RadarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto screenToWorld = [&](int sx, int sy, int cw, int ch, double& wx, double& wz) {
        double cx = g_hasMyPos ? static_cast<double>(g_myX) : 8200.0;
        double cz = g_hasMyPos ? static_cast<double>(g_myZ) : 5600.0;
        wx = cx + (sx - cw * 0.5) / g_radarZoom;
        wz = cz - (sy - ch * 0.5) / g_radarZoom;
    };
    auto worldToScreen = [&](double wx, double wz, int cw, int ch, int& sx, int& sy) {
        double cx = g_hasMyPos ? static_cast<double>(g_myX) : 8200.0;
        double cz = g_hasMyPos ? static_cast<double>(g_myZ) : 5600.0;
        sx = static_cast<int>(cw * 0.5 + (wx - cx) * g_radarZoom);
        sy = static_cast<int>(ch * 0.5 - (wz - cz) * g_radarZoom);
    };

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        if (cw > 0 && ch > 0 && g_radarGdi.Ensure(hdc, cw, ch)) {
            HDC memDC = g_radarGdi.memDC;
            FillRect(memDC, &rc, g_radarGdi.bgBrush);

            // Grid
            HGDIOBJ oldPen = SelectObject(memDC, g_radarGdi.gridPen);
            int step = static_cast<int>(200.0 * g_radarZoom);
            if (step < 20) step = 20;
            for (int x = (cw / 2) % step; x < cw; x += step) {
                MoveToEx(memDC, x, 0, nullptr); LineTo(memDC, x, ch);
            }
            for (int y = (ch / 2) % step; y < ch; y += step) {
                MoveToEx(memDC, 0, y, nullptr); LineTo(memDC, cw, y);
            }
            SelectObject(memDC, oldPen);

            // Scan range circle (360 raw units = 36.0 game units)
            int rad = static_cast<int>(360.0 * g_radarZoom);
            HGDIOBJ oldBr = SelectObject(memDC, GetStockObject(NULL_BRUSH));
            oldPen = SelectObject(memDC, g_radarGdi.rngPen);
            Ellipse(memDC, cw / 2 - rad, ch / 2 - rad, cw / 2 + rad, ch / 2 + rad);
            SelectObject(memDC, oldPen);
            SelectObject(memDC, oldBr);

            // Merchants: 2-pass layered draw (background muted dots first, then search/opportunities/selected/target on top)
            std::string radarSearchLower;
            if (g_searchEdit) {
                wchar_t sw[128]{};
                GetWindowTextW(g_searchEdit, sw, 128);
                radarSearchLower = WideToUtf8(sw);
                for (char& c : radarSearchLower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            }
            bool hasFocus = (g_navSid != 0 || g_selSellSid != 0 || g_selBuySid != 0 || !radarSearchLower.empty());

            auto drawDot = [&](int sx, int sy, int r, COLORREF fill, COLORREF ring, int ringW) {
                if (ringW <= 1) {
                    oldBr = SelectObject(memDC, GetStockObject(DC_BRUSH));
                    oldPen = SelectObject(memDC, GetStockObject(DC_PEN));
                    SetDCBrushColor(memDC, fill);
                    SetDCPenColor(memDC, ring);
                    Ellipse(memDC, sx - r, sy - r, sx + r + 1, sy + r + 1);
                    SelectObject(memDC, oldBr);
                    SelectObject(memDC, oldPen);
                } else {
                    oldBr = SelectObject(memDC, GetStockObject(DC_BRUSH));
                    SetDCBrushColor(memDC, fill);
                    HPEN pen = CreatePen(PS_SOLID, ringW, ring);
                    oldPen = SelectObject(memDC, pen);
                    Ellipse(memDC, sx - r, sy - r, sx + r + 1, sy + r + 1);
                    SelectObject(memDC, oldBr);
                    SelectObject(memDC, oldPen);
                    DeleteObject(pen);
                }
            };

            auto drawTag = [&](int sx, int sy, const wchar_t* tag, COLORREF col) {
                SetBkMode(memDC, TRANSPARENT);
                HFONT oldF = static_cast<HFONT>(SelectObject(memDC, g_font ? g_font : GetStockObject(DEFAULT_GUI_FONT)));
                int tx = (sx + 95 > cw) ? (sx - 85) : (sx + 9);
                int ty = (sy < 12) ? (sy + 8) : (sy - 8);
                int len = static_cast<int>(wcslen(tag));
                SetTextColor(memDC, RGB(8, 10, 14));
                TextOutW(memDC, tx + 1, ty + 1, tag, len);
                SetTextColor(memDC, col);
                TextOutW(memDC, tx, ty, tag, len);
                SelectObject(memDC, oldF);
            };

            struct PriorityDot {
                uint16_t sid;
                int sx;
                int sy;
                bool searchHit;
            };
            std::vector<PriorityDot> priorityDots;

            for (const auto& [sid, m] : g_merchants) {
                if (!m.active || !m.hasPos) continue;
                int sx = 0, sy = 0;
                worldToScreen(m.posX, m.posZ, cw, ch, sx, sy);
                if (sx < -12 || sx > cw + 12 || sy < -12 || sy > ch + 12) continue;

                bool isSpecial = (sid == g_navSid || sid == g_selSellSid || sid == g_selBuySid || sid == g_hoverSid);
                bool searchHit = (!radarSearchLower.empty() && m.searchHit);
                if (isSpecial || searchHit || m.hasAlert || m.hasOpportunity) {
                    priorityDots.push_back({ sid, sx, sy, searchHit });
                    continue;
                }

                COLORREF col = RGB(110, 120, 135);
                int r = 2;
                if (hasFocus) {
                    col = RGB(40, 46, 58);
                    r = 2;
                } else if (g_radarMode == 1 || g_radarMode == 2) {
                    col = RGB(45, 52, 64);
                    r = 2;
                } else {
                    bool inRange = (!g_hasMyPos || !m.hasPos || SellerDistSq(m) <= g_maxScanDistSq);
                    if (m.scanned) { col = m.isBuying ? RGB(38, 135, 165) : RGB(45, 145, 80); r = 2; }
                    else if (sid == g_scanSid || g_inQueue.count(sid)) { col = RGB(220, 185, 50); r = 3; }
                    else if (m.busySkip) { col = RGB(210, 55, 65); r = 2; }
                    else if (m.busyTemp) { col = RGB(235, 110, 150); r = 3; }
                    else if (!inRange) { col = RGB(64, 70, 82); r = 2; }
                    else if (m.failed && m.failCount >= 3) { col = RGB(185, 100, 38); r = 2; }
                }
                drawDot(sx, sy, r, col, col, 1);
            }

            // Connector line between selected Seller and selected Buyer if both exist
            if (g_selSellSid != 0 && g_selBuySid != 0 && g_selSellSid != g_selBuySid) {
                auto sit = g_merchants.find(g_selSellSid);
                auto bit = g_merchants.find(g_selBuySid);
                if (sit != g_merchants.end() && bit != g_merchants.end() &&
                    sit->second.active && bit->second.active && sit->second.hasPos && bit->second.hasPos) {
                    int sx1 = 0, sy1 = 0, sx2 = 0, sy2 = 0;
                    worldToScreen(sit->second.posX, sit->second.posZ, cw, ch, sx1, sy1);
                    worldToScreen(bit->second.posX, bit->second.posZ, cw, ch, sx2, sy2);
                    HPEN pairPen = CreatePen(PS_DOT, 1, RGB(120, 230, 255));
                    oldPen = SelectObject(memDC, pairPen);
                    MoveToEx(memDC, sx1, sy1, nullptr);
                    LineTo(memDC, sx2, sy2);
                    SelectObject(memDC, oldPen);
                    DeleteObject(pairPen);
                }
            }

            // Pass 2: priority dots on top
            for (const auto& pd : priorityDots) {
                const auto& m = g_merchants[pd.sid];
                if (pd.sid == g_navSid) continue; // drawn last with arrow
                if (pd.sid == g_selSellSid) {
                    drawDot(pd.sx, pd.sy, 6, RGB(255, 195, 40), RGB(255, 255, 255), 2);
                    drawTag(pd.sx, pd.sy, L"SATICI", RGB(255, 215, 80));
                } else if (pd.sid == g_selBuySid) {
                    drawDot(pd.sx, pd.sy, 6, RGB(40, 235, 255), RGB(255, 255, 255), 2);
                    drawTag(pd.sx, pd.sy, L"ALICI", RGB(100, 245, 255));
                } else if (pd.searchHit) {
                    drawDot(pd.sx, pd.sy, 5, m.isBuying ? RGB(40, 235, 255) : RGB(80, 255, 120), RGB(255, 255, 255), 2);
                } else if (m.hasAlert) {
                    drawDot(pd.sx, pd.sy, 5, RGB(255, 80, 180), RGB(255, 215, 0), 2);
                } else if (m.hasOpportunity) {
                    drawDot(pd.sx, pd.sy, 4, RGB(255, 215, 40), RGB(255, 245, 180), 1);
                } else if (pd.sid == g_hoverSid) {
                    drawDot(pd.sx, pd.sy, 5, m.isBuying ? RGB(50, 200, 240) : RGB(60, 220, 110), RGB(255, 255, 255), 2);
                }
            }

            // Navigation line + directional arrowhead + target double-ring
            if (g_hasMyPos && (g_walking || g_navSid != 0)) {
                uint16_t nx = g_walkTargetX, nz = g_walkTargetZ;
                bool drawNav = g_walking;
                bool navIsBuy = false;
                if (g_navSid != 0) {
                    auto nit = g_merchants.find(g_navSid);
                    if (nit != g_merchants.end() && nit->second.active && nit->second.hasPos) {
                        navIsBuy = nit->second.isBuying;
                        if (!drawNav) {
                            nx = nit->second.posX;
                            nz = nit->second.posZ;
                            drawNav = true;
                        }
                    }
                }
                if (drawNav) {
                    if (g_walking && g_walkPathIdx < g_walkPath.size()) {
                        HPEN astarPen = CreatePen(PS_SOLID, 2, RGB(80, 255, 140));
                        oldPen = SelectObject(memDC, astarPen);
                        MoveToEx(memDC, cw / 2, ch / 2, nullptr);
                        for (size_t pi = g_walkPathIdx; pi < g_walkPath.size(); ++pi) {
                            int px = 0, py = 0;
                            worldToScreen(g_walkPath[pi].x, g_walkPath[pi].z, cw, ch, px, py);
                            LineTo(memDC, px, py);
                        }
                        SelectObject(memDC, oldPen);
                        DeleteObject(astarPen);
                    }
                    int tx = 0, ty = 0;
                    worldToScreen(nx, nz, cw, ch, tx, ty);
                    HPEN navPen = CreatePen(PS_SOLID, 2, RGB(220, 120, 255));
                    oldPen = SelectObject(memDC, navPen);
                    MoveToEx(memDC, cw / 2, ch / 2, nullptr);
                    LineTo(memDC, tx, ty);
                    // Arrowhead pointing into target
                    double ddx = static_cast<double>(tx - cw / 2);
                    double ddy = static_cast<double>(ty - ch / 2);
                    double plen = sqrt(ddx * ddx + ddy * ddy);
                    if (plen > 14.0) {
                        double ux = ddx / plen, uy = ddy / plen;
                        int ax = static_cast<int>(tx - ux * 10.0);
                        int ay = static_cast<int>(ty - uy * 10.0);
                        int lx = static_cast<int>(ax - uy * 5.0);
                        int ly = static_cast<int>(ay + ux * 5.0);
                        int rx = static_cast<int>(ax + uy * 5.0);
                        int ry = static_cast<int>(ay - ux * 5.0);
                        MoveToEx(memDC, tx, ty, nullptr); LineTo(memDC, lx, ly);
                        MoveToEx(memDC, tx, ty, nullptr); LineTo(memDC, rx, ry);
                    }
                    SelectObject(memDC, oldPen);
                    DeleteObject(navPen);

                    drawDot(tx, ty, 7, navIsBuy ? RGB(40, 235, 255) : RGB(255, 195, 40), RGB(255, 255, 255), 2);
                    HPEN ringPen = CreatePen(PS_SOLID, 2, RGB(220, 120, 255));
                    oldBr = SelectObject(memDC, GetStockObject(NULL_BRUSH));
                    oldPen = SelectObject(memDC, ringPen);
                    Ellipse(memDC, tx - 11, ty - 11, tx + 12, ty + 12);
                    SelectObject(memDC, oldBr);
                    SelectObject(memDC, oldPen);
                    DeleteObject(ringPen);

                    double distM = hypot(static_cast<double>(nx) - static_cast<double>(g_myX),
                                         static_cast<double>(nz) - static_cast<double>(g_myZ)) / 10.0;
                    wchar_t htag[48]{};
                    const wchar_t* navLabel = (g_navSid == 0) ? L"NOKTA" : (navIsBuy ? L"ALICI" : L"SATICI");
                    swprintf_s(htag, L"%s %.1fm", navLabel, distM);
                    drawTag(tx, ty, htag, RGB(240, 185, 255));
                }
            }

            // User-selected custom Oto-Tur waypoints & route
            if (!g_userTourPoints.empty()) {
                if (g_userTourPoints.size() >= 2) {
                    SetBkMode(memDC, TRANSPARENT);
                    HPEN pathPen = CreatePen(PS_DASH, 1, RGB(0, 210, 225));
                    oldPen = SelectObject(memDC, pathPen);
                    bool drawClosed = IsTourClosedLoop(g_userTourPoints);
                    size_t segLimit = drawClosed ? g_userTourPoints.size() : (g_userTourPoints.size() - 1);
                    for (size_t i = 0; i < segLimit; ++i) {
                        size_t ni = (i + 1) % g_userTourPoints.size();
                        int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
                        worldToScreen(g_userTourPoints[i].x, g_userTourPoints[i].z, cw, ch, x1, y1);
                        worldToScreen(g_userTourPoints[ni].x, g_userTourPoints[ni].z, cw, ch, x2, y2);
                        MoveToEx(memDC, x1, y1, nullptr);
                        LineTo(memDC, x2, y2);
                    }
                    SelectObject(memDC, oldPen);
                    DeleteObject(pathPen);
                }
                SetBkMode(memDC, TRANSPARENT);
                HFONT oldF = static_cast<HFONT>(SelectObject(memDC, g_font ? g_font : GetStockObject(DEFAULT_GUI_FONT)));
                for (size_t i = 0; i < g_userTourPoints.size(); ++i) {
                    int wx = 0, wy = 0;
                    worldToScreen(g_userTourPoints[i].x, g_userTourPoints[i].z, cw, ch, wx, wy);
                    if (wx < -20 || wx > cw + 20 || wy < -20 || wy > ch + 20) continue;
                    bool isCurTarget = (g_tourPhase != TourPhase::Off && !g_tourInDetour && i == g_tourIdx);
                    drawDot(wx, wy, isCurTarget ? 10 : 8,
                        isCurTarget ? RGB(255, 215, 0) : RGB(0, 215, 235),
                        isCurTarget ? RGB(255, 255, 255) : RGB(255, 215, 0), 2);
                    wchar_t numBuf[16]{};
                    swprintf_s(numBuf, L"%zu", i + 1);
                    RECT tr{ wx - 12, wy - 10, wx + 13, wy + 11 };
                    SetTextColor(memDC, RGB(10, 14, 20));
                    DrawTextW(memDC, numBuf, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
                SelectObject(memDC, oldF);
            }

            if (!g_tourDynDetours.empty()) {
                if (g_tourDynDetours.size() >= 2) {
                    HPEN detPen = CreatePen(PS_DOT, 1, RGB(255, 165, 0));
                    oldPen = SelectObject(memDC, detPen);
                    for (size_t i = 0; i + 1 < g_tourDynDetours.size(); ++i) {
                        int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
                        worldToScreen(g_tourDynDetours[i].x, g_tourDynDetours[i].z, cw, ch, x1, y1);
                        worldToScreen(g_tourDynDetours[i + 1].x, g_tourDynDetours[i + 1].z, cw, ch, x2, y2);
                        MoveToEx(memDC, x1, y1, nullptr);
                        LineTo(memDC, x2, y2);
                    }
                    SelectObject(memDC, oldPen);
                    DeleteObject(detPen);
                }
                for (size_t i = 0; i < g_tourDynDetours.size(); ++i) {
                    int dxp = 0, dyp = 0;
                    worldToScreen(g_tourDynDetours[i].x, g_tourDynDetours[i].z, cw, ch, dxp, dyp);
                    if (dxp < -20 || dxp > cw + 20 || dyp < -20 || dyp > ch + 20) continue;
                    bool isCurDet = (g_tourInDetour && i == g_tourDetourIdx);
                    drawDot(dxp, dyp, isCurDet ? 8 : 6,
                        isCurDet ? RGB(255, 140, 0) : RGB(220, 120, 30),
                        RGB(255, 255, 255), isCurDet ? 2 : 1);
                }
            }

            // Player center marker
            oldPen = SelectObject(memDC, g_radarGdi.plPen);
            MoveToEx(memDC, cw / 2 - 6, ch / 2, nullptr); LineTo(memDC, cw / 2 + 7, ch / 2);
            MoveToEx(memDC, cw / 2, ch / 2 - 6, nullptr); LineTo(memDC, cw / 2, ch / 2 + 7);
            SelectObject(memDC, oldPen);

            // Corner HUD hints
            {
                SetBkMode(memDC, TRANSPARENT);
                HFONT oldF = static_cast<HFONT>(SelectObject(memDC, g_font ? g_font : GetStockObject(DEFAULT_GUI_FONT)));
                wchar_t zbuf[48]{};
                swprintf_s(zbuf, L"36m · %.1fx", g_radarZoom);
                SetTextColor(memDC, RGB(145, 160, 180));
                TextOutW(memDC, 6, 4, zbuf, static_cast<int>(wcslen(zbuf)));
                if (hasFocus) {
                    const wchar_t* ft = L"ODAK AKTIF";
                    SetTextColor(memDC, RGB(255, 200, 75));
                    TextOutW(memDC, std::max(6, cw - 78), 4, ft, static_cast<int>(wcslen(ft)));
                }
                SelectObject(memDC, oldF);
            }

            BitBlt(hdc, 0, 0, cw, ch, memDC, 0, 0, SRCCOPY);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        short delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta > 0) g_radarZoom *= 1.18;
        else g_radarZoom /= 1.18;
        if (g_radarZoom < 0.08) g_radarZoom = 0.08;
        if (g_radarZoom > 1.50) g_radarZoom = 1.50;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        int mx = static_cast<int>(static_cast<short>(LOWORD(lp)));
        int my = static_cast<int>(static_cast<short>(HIWORD(lp)));
        uint16_t bestSid = 0;
        int bestD2 = 64; // <= 8px
        for (const auto& [sid, m] : g_merchants) {
            if (!m.active || !m.hasPos) continue;
            int sx = 0, sy = 0;
            worldToScreen(m.posX, m.posZ, cw, ch, sx, sy);
            int dx = sx - mx, dy = sy - my;
            int d2 = dx * dx + dy * dy;
            if (d2 < bestD2) {
                bestD2 = d2;
                bestSid = sid;
            }
        }
        if (bestSid != g_hoverSid) {
            g_hoverSid = bestSid;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (bestSid != 0) {
                const auto& m = g_merchants[bestSid];
                bool inRange = (!g_hasMyPos || !m.hasPos || SellerDistSq(m) <= g_maxScanDistSq);
                const wchar_t* st = m.scanned ? L"TARANDI" : (m.busySkip ? L"MESGUL (Baskasi bakiyor)" : (m.busyTemp ? L"TEKRAR DENENECEK" : (inRange ? (m.failed ? L"ACILAMADI" : L"SIRADA") : L"MENZIL DISI (>36m)")));
                double dist = (g_hasMyPos && m.hasPos)
                    ? (sqrt(static_cast<double>(SellerDistSq(m))) / 10.0) : -1.0;
                std::wstring sname = Utf8ToWide(m.sellerName);
                std::string topItems;
                int shown = 0;
                for (const auto& sl : m.slots) {
                    if (sl.itemId == 0 || sl.price == 0 || sl.count == 0) continue;
                    std::string nm = ResolveItemName(sl.itemId);
                    if (nm.size() > 18) nm.resize(18);
                    if (shown > 0) topItems += " | ";
                    topItems += nm + ":" + FormatCommas(sl.price);
                    if (++shown >= 2) break;
                }
                std::wstring topW = Utf8ToWide(topItems);
                if (sname.size() > 40) sname.resize(40);
                wchar_t distBuf[32]{};
                if (dist >= 0.0) swprintf_s(distBuf, L"%.1fm", dist);
                else wcscpy_s(distBuf, L"-");
                std::wstring info = sname + (sname.empty() ? L"" : L" ");
                wchar_t sidPart[64]{};
                swprintf_s(sidPart, L"0x%04X (%s) | %s | %s\n", bestSid, m.isBuying ? L"Buy" : L"Sell", st, distBuf);
                info += sidPart;
                info += topW.empty() ? L"Yesil=Tarandi Turkuaz=Buy Sari=Sira Gri=Menzil Disi Turuncu=Acilamadi Pembe=Mesgul" : topW;
                SetWindowTextW(g_radarInfoLbl, info.c_str());
            } else if (g_radarInfoLbl) {
                if (g_navSid != 0) {
                    auto nit = g_merchants.find(g_navSid);
                    if (nit != g_merchants.end() && nit->second.active) {
                        double distM = (g_hasMyPos && nit->second.hasPos) ? sqrt(static_cast<double>(SellerDistSq(nit->second))) / 10.0 : 0.0;
                        std::wstring ns = Utf8ToWide(nit->second.sellerName.empty() ? "Pazar" : nit->second.sellerName);
                        if (ns.size() > 40) ns.resize(40);
                        wchar_t info[192]{};
                        swprintf_s(info, L"HEDEF: %s (%.1fm) — Mor cizgiyi takip et | SagTik=Iptal",
                            ns.c_str(), distM);
                        SetWindowTextW(g_radarInfoLbl, info);
                    }
                } else {
                    SetWindowTextW(g_radarInfoLbl, L"Harita: Tekerlek=Zoom | Tik=Filtre/Git | SagTik=Temizle\nYesil=Tarandi Turkuaz=Buy Sari=Sira Gri=Menzil Disi Turuncu=Acilamadi Pembe=Mesgul");
                }
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hoverSid != 0) {
            g_hoverSid = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (g_radarInfoLbl) {
                if (g_navSid != 0) {
                    auto nit = g_merchants.find(g_navSid);
                    if (nit != g_merchants.end() && nit->second.active) {
                        double distM = (g_hasMyPos && nit->second.hasPos) ? sqrt(static_cast<double>(SellerDistSq(nit->second))) / 10.0 : 0.0;
                        std::wstring ns = Utf8ToWide(nit->second.sellerName.empty() ? "Pazar" : nit->second.sellerName);
                        if (ns.size() > 40) ns.resize(40);
                        wchar_t info[192]{};
                        swprintf_s(info, L"HEDEF: %s (%.1fm) — Mor cizgiyi takip et | SagTik=Iptal",
                            ns.c_str(), distM);
                        SetWindowTextW(g_radarInfoLbl, info);
                    }
                } else {
                    SetWindowTextW(g_radarInfoLbl, L"Harita: Tekerlek=Zoom | Tik=Filtre/Git | SagTik=Temizle\nYesil=Tarandi Turkuaz=Buy Sari=Sira Gri=Menzil Disi Turuncu=Acilamadi Pembe=Mesgul");
                }
            }
        }
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        if ((GetKeyState(VK_CONTROL) & 0x8000) && g_hasMyPos) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int mx = static_cast<int>(static_cast<short>(LOWORD(lp)));
            int my = static_cast<int>(static_cast<short>(HIWORD(lp)));
            double wx = 0.0, wz = 0.0;
            screenToWorld(mx, my, rc.right - rc.left, rc.bottom - rc.top, wx, wz);
            uint16_t ux = static_cast<uint16_t>(std::max(0.0, std::min(65535.0, wx)));
            uint16_t uz = static_cast<uint16_t>(std::max(0.0, std::min(65535.0, wz)));
            AddUserTourPoint(ux, uz);
            return 0;
        }
        if (g_hoverSid != 0) {
            wchar_t buf[16]{};
            swprintf_s(buf, L"0x%04X", g_hoverSid);
            SetWindowTextW(g_searchEdit, buf);
        }
        return 0;
    case WM_RBUTTONDOWN: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
        int mx = static_cast<int>(static_cast<short>(LOWORD(lp)));
        int my = static_cast<int>(static_cast<short>(HIWORD(lp)));
        for (size_t i = 0; i < g_userTourPoints.size(); ++i) {
            int wx = 0, wy = 0;
            worldToScreen(g_userTourPoints[i].x, g_userTourPoints[i].z, cw, ch, wx, wy);
            int dx = wx - mx, dy = wy - my;
            if (dx * dx + dy * dy <= 100) {
                RemoveUserTourPoint(i);
                return 0;
            }
        }
        g_selSellSid = 0;
        g_selBuySid = 0;
        if (g_tourPhase == TourPhase::WalkingToOpportunity) StopTour();
        else if (g_walking && g_tourPhase == TourPhase::Off) StopWalking();
        else { g_navSid = 0; g_walkSid = 0; }
        SetWindowTextW(g_searchEdit, L"");
        if (g_radarInfoLbl) {
            SetWindowTextW(g_radarInfoLbl, L"Harita: Tekerlek=Zoom | Tik=Filtre/Git | SagTik=Temizle\nYesil=Tarandi Turkuaz=Buy Sari=Sira Gri=Menzil Disi Turuncu=Acilamadi Pembe=Mesgul");
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        if (g_listView) ListView_SetItemState(g_listView, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        if (g_arbListView) ListView_SetItemState(g_arbListView, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        if (g_misListView) ListView_SetItemState(g_misListView, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        return 0;
    }
    case WM_DESTROY:
        g_radarGdi.Release();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_font = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        g_boldFont = CreateFontW(16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        auto makeCtrl = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int id) -> HWND {
            HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
            return c;
        };

        g_searchEdit = makeCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, IDC_SEARCH_EDIT);
        SendMessageW(g_searchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Ara: Esya adi, ID veya Satici"));

        g_maxPriceEdit = makeCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL, IDC_MAXPRICE_EDIT);
        SendMessageW(g_maxPriceEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Max Fiyat (Noah)"));

        g_btnShowAll = makeCtrl(L"BUTTON", L"Tumunu Goster", BS_PUSHBUTTON, IDC_BTN_SHOW_ALL);
        g_btnPause = makeCtrl(L"BUTTON", L"Taramayi Baslat", BS_PUSHBUTTON, IDC_BTN_PAUSE);
        g_btnWalk = makeCtrl(L"BUTTON", L"Saticiya Git", BS_PUSHBUTTON, IDC_BTN_WALK);
        g_btnOpenMkt = makeCtrl(L"BUTTON", L"Satici Ac", BS_PUSHBUTTON, IDC_BTN_OPEN_MKT);
        g_btnWalkBuy = makeCtrl(L"BUTTON", L"Aliciya Git", BS_PUSHBUTTON, IDC_BTN_WALK_BUY);
        g_btnOpenBuy = makeCtrl(L"BUTTON", L"Alici Ac", BS_PUSHBUTTON, IDC_BTN_OPEN_BUY);
        g_btnTour = makeCtrl(L"BUTTON", L"Oto-Tur", BS_PUSHBUTTON, IDC_BTN_TOUR);
        g_btnScanAll = makeCtrl(L"BUTTON", L"Tumunu Tara", BS_PUSHBUTTON, IDC_BTN_SCAN_ALL);
        g_chkAuto = makeCtrl(L"BUTTON", L"Oto-Takip", BS_AUTOCHECKBOX, IDC_CHK_AUTO);
        SendMessageW(g_chkAuto, BM_SETCHECK, BST_CHECKED, 0);
        g_chkBuy = makeCtrl(L"BUTTON", L"Buy Tara", BS_AUTOCHECKBOX, IDC_CHK_BUY);
        SendMessageW(g_chkBuy, BM_SETCHECK, BST_CHECKED, 0);
        g_chkMenissah = makeCtrl(L"BUTTON", L"En Ucuz (Menissah)", BS_AUTOCHECKBOX, IDC_CHK_MENISSAH);
        g_chkAlert = makeCtrl(L"BUTTON", L"Sesli Alarm", BS_AUTOCHECKBOX, IDC_CHK_ALERT);
        ShowWindow(g_chkAlert, SW_HIDE);
        g_chkRadar = makeCtrl(L"BUTTON", L"Harita", BS_AUTOCHECKBOX, IDC_CHK_RADAR);
        SendMessageW(g_chkRadar, BM_SETCHECK, BST_CHECKED, 0);

        g_cmbSort = CreateWindowExW(0, WC_COMBOBOXW, L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CMB_SORT)), nullptr, nullptr);
        SendMessageW(g_cmbSort, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        SendMessageW(g_cmbSort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Sirala: Varsayilan"));
        SendMessageW(g_cmbSort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Sirala: Ucuzdan Pahaliya"));
        SendMessageW(g_cmbSort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Sirala: Pahalidan Ucuza"));
        SendMessageW(g_cmbSort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Sirala: Ada Gore"));
        SendMessageW(g_cmbSort, CB_SETCURSEL, 0, 0);

        g_cmbRadar = CreateWindowExW(0, WC_COMBOBOXW, L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CMB_RADAR)), nullptr, nullptr);
        SendMessageW(g_cmbRadar, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        SendMessageW(g_cmbRadar, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Radar: Tarama Durumu"));
        SendMessageW(g_cmbRadar, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Radar: Firsatlar"));
        SendMessageW(g_cmbRadar, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Radar: Arama Odagi"));
        SendMessageW(g_cmbRadar, CB_SETCURSEL, 0, 0);

        g_btnReset = makeCtrl(L"BUTTON", L"Yeniden Tara", BS_PUSHBUTTON, IDC_BTN_RESET);
        g_btnSaveJson = makeCtrl(L"BUTTON", L"JSON Kaydet", BS_PUSHBUTTON, IDC_BTN_SAVE_JSON);
        g_chkOnlyProfit = makeCtrl(L"BUTTON", L"Sadece Karli (>0)", BS_AUTOCHECKBOX, IDC_CHK_PROFIT);
        SendMessageW(g_chkOnlyProfit, BM_SETCHECK, BST_CHECKED, 0);
        g_arbSummaryLbl = makeCtrl(L"STATIC", L"Taranan fiyatlar · Vergi/komisyon haric", 0, IDC_ARB_SUMMARY);
        ShowWindow(g_arbSummaryLbl, SW_HIDE);

        g_tabCtrl = CreateWindowExW(0, WC_TABCONTROLW, L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, 100, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TAB_MAIN)), nullptr, nullptr);
        SendMessageW(g_tabCtrl, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        TCITEMW tie{};
        tie.mask = TCIF_TEXT;
        tie.pszText = const_cast<LPWSTR>(L"Satis Pazari");
        TabCtrl_InsertItem(g_tabCtrl, 0, &tie);
        tie.pszText = const_cast<LPWSTR>(L"Alis Pazari");
        TabCtrl_InsertItem(g_tabCtrl, 1, &tie);
        tie.pszText = const_cast<LPWSTR>(L"Buy > Sell");
        TabCtrl_InsertItem(g_tabCtrl, 2, &tie);
        tie.pszText = const_cast<LPWSTR>(L"Yanlis Fiyat (Kayitli vs Guncel)");
        TabCtrl_InsertItem(g_tabCtrl, 3, &tie);

        WNDCLASSEXW rwc{};
        rwc.cbSize = sizeof(rwc);
        rwc.lpfnWndProc = RadarWndProc;
        rwc.hInstance = GetModuleHandleW(nullptr);
        rwc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        rwc.lpszClassName = L"Ko4FunRadarClass";
        RegisterClassExW(&rwc);

        g_radarHwnd = CreateWindowExW(WS_EX_CLIENTEDGE, L"Ko4FunRadarClass", L"",
            WS_CHILD | WS_VISIBLE, 0, 0, 100, 100, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_RADAR_PANEL)), nullptr, nullptr);
        g_radarInfoLbl = makeCtrl(L"STATIC",
            L"Harita: Tekerlek=Zoom | Tik=Filtre/Git | SagTik=Temizle\nYesil=Tarandi Turkuaz=Buy Sari=Sira Gri=Menzil Disi Turuncu=Acilamadi Pembe=Mesgul",
            0, IDC_RADAR_INFO);

        g_listView = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDATA,
            0, 0, 100, 100, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LISTVIEW)), nullptr, nullptr);
        SendMessageW(g_listView, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        ListView_SetExtendedListViewStyle(g_listView,
            LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        const struct { const wchar_t* title; int width; } cols[] = {
            { L"Satici", 145 },
            { L"Tip", 48 },
            { L"Durum", 88 },
            { L"Slot", 42 },
            { L"Esya Adi", 240 },
            { L"Item ID", 88 },
            { L"Adet", 48 },
            { L"Dur", 55 },
            { L"Fiyat (Noah)", 120 },
            { L"Mesafe", 58 },
            { L"Saat", 68 },
        };
        for (int i = 0; i < ARRAYSIZE(cols); ++i) {
            LVCOLUMNW lvc{};
            lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            lvc.pszText = const_cast<LPWSTR>(cols[i].title);
            lvc.cx = cols[i].width;
            lvc.iSubItem = i;
            ListView_InsertColumn(g_listView, i, &lvc);
        }

        g_arbListView = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDATA,
            0, 0, 100, 100, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ARB_LISTVIEW)), nullptr, nullptr);
        SendMessageW(g_arbListView, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        ListView_SetExtendedListViewStyle(g_arbListView,
            LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        const struct { const wchar_t* title; int width; } arbCols[] = {
            { L"Esya Adi", 240 },
            { L"Islem", 95 },
            { L"Satis (Sell)", 115 },
            { L"Satici", 185 },
            { L"Alis / Piyasa", 115 },
            { L"Alici / Referans", 185 },
            { L"Net Kar (Noah)", 120 },
            { L"Kar %", 65 },
            { L"Pazar (S/B)", 75 },
        };
        for (int i = 0; i < ARRAYSIZE(arbCols); ++i) {
            LVCOLUMNW lvc{};
            lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            lvc.pszText = const_cast<LPWSTR>(arbCols[i].title);
            lvc.cx = arbCols[i].width;
            lvc.iSubItem = i;
            ListView_InsertColumn(g_arbListView, i, &lvc);
        }

        g_misListView = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDATA,
            0, 0, 100, 100, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_MIS_LISTVIEW)), nullptr, nullptr);
        SendMessageW(g_misListView, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        ListView_SetExtendedListViewStyle(g_misListView,
            LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        const struct { const wchar_t* title; int width; } misCols[] = {
            { L"Esya Adi", 250 },
            { L"Kayitli Fiyat", 130 },
            { L"Guncel Fiyat", 130 },
            { L"Indirim (Noah)", 150 },
            { L"Dusus %", 75 },
            { L"Satici", 210 },
        };
        for (int i = 0; i < ARRAYSIZE(misCols); ++i) {
            LVCOLUMNW lvc{};
            lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            lvc.pszText = const_cast<LPWSTR>(misCols[i].title);
            lvc.cx = misCols[i].width;
            lvc.iSubItem = i;
            ListView_InsertColumn(g_misListView, i, &lvc);
        }

        g_btnTourAdd = makeCtrl(L"BUTTON", L"Nokta Ekle", BS_PUSHBUTTON, IDC_BTN_TOUR_ADD);
        g_btnTourRec = makeCtrl(L"BUTTON", L"Rota Kaydet", BS_PUSHBUTTON, IDC_BTN_TOUR_REC);
        g_btnTourAuto = makeCtrl(L"BUTTON", L"Oto-Rota", BS_PUSHBUTTON, IDC_BTN_TOUR_AUTO);
        g_btnTourClear = makeCtrl(L"BUTTON", L"Temizle", BS_PUSHBUTTON, IDC_BTN_TOUR_CLEAR);

        g_btnMisSave = makeCtrl(L"BUTTON", L"Kaydet & Karsilastir", BS_PUSHBUTTON, IDC_BTN_MIS_SAVE);
        g_btnMisHideGrp = makeCtrl(L"BUTTON", L"Grubu Gizle", BS_PUSHBUTTON, IDC_BTN_MIS_HIDE_GRP);
        g_btnMisClrIgn = makeCtrl(L"BUTTON", L"Gizli (0)", BS_PUSHBUTTON, IDC_BTN_MIS_CLR_IGN);
        g_lblMisSlot = makeCtrl(L"STATIC", L"", SS_ENDELLIPSIS, IDC_LBL_MIS_SLOT);
        ShowWindow(g_btnMisSave, SW_HIDE);
        ShowWindow(g_btnMisHideGrp, SW_HIDE);
        ShowWindow(g_btnMisClrIgn, SW_HIDE);
        ShowWindow(g_lblMisSlot, SW_HIDE);
        UpdateMisSlotLabel();
        UpdateMisIgnoreButton();

        g_statusBar = CreateWindowExW(0, STATUSCLASSNAMEW, L"",
            WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUSBAR)), nullptr, nullptr);
        SendMessageW(g_statusBar, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

        SetTimer(hwnd, TIMER_SCAN, 20, nullptr);
        SetTimer(hwnd, TIMER_JSON, 500, nullptr);
        SetTimer(hwnd, TIMER_UI, 200, nullptr);
        SetTimer(hwnd, TIMER_WALK, 15, nullptr);
        FlushStatusBarNow();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<LPMINMAXINFO>(lp);
        if (mmi) {
            RECT r{ 0, 0, 960, 420 };
            DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
            if (style != 0) AdjustWindowRectEx(&r, style, FALSE, exStyle);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
        }
        return 0;
    }
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) return 0;
        LayoutControls(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if ((id == IDC_SEARCH_EDIT || id == IDC_MAXPRICE_EDIT) && code == EN_CHANGE) {
            if (id == IDC_SEARCH_EDIT) {
                wchar_t sw[128]{};
                GetWindowTextW(g_searchEdit, sw, 128);
                std::string sl = WideToUtf8(sw);
                for (char& c : sl) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                for (auto& [msid, mm] : g_merchants) {
                    if (sl.empty()) { mm.searchHit = false; continue; }
                    bool hit = false;
                    char sidBuf[16]{};
                    snprintf(sidBuf, sizeof(sidBuf), "0x%04x", msid);
                    if (std::string(sidBuf).find(sl) != std::string::npos) hit = true;
                    if (!hit && !mm.sellerName.empty()) {
                        std::string sn = mm.sellerName;
                        for (char& c : sn) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                        if (sn.find(sl) != std::string::npos) hit = true;
                    }
                    if (!hit) {
                        for (const auto& s : mm.slots) {
                            if (s.itemId == 0 || s.count == 0) continue;
                            std::string nm = ResolveItemName(s.itemId);
                            for (char& c : nm) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                            if (nm.find(sl) != std::string::npos) { hit = true; break; }
                        }
                    }
                    mm.searchHit = hit;
                }
            }
            RebuildActiveTab();
            if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
        } else if (id == IDC_BTN_PAUSE) {
            g_scanPaused = !g_scanPaused;
            if (g_scanPaused) {
                if (g_tourPhase != TourPhase::Off) StopTour();
                if (g_scanPhase == ScanPhase::WaitMerchantReply ||
                    g_scanPhase == ScanPhase::WaitCloseConfirm ||
                    g_scanServerOpenOp != 0) {
                    if (g_scanServerOpenOp == 0x23 || g_scanCloseOp == 0x27) {
                        SendPipeHex("68 27");
                    } else if (g_scanServerOpenOp == 0x05 || g_scanCloseOp == 0x08) {
                        SendPipeHex("68 08");
                    } else {
                        SendPipeHex("68 08");
                        SendPipeHex("68 27");
                    }
                }
                g_scanPhase = ScanPhase::Idle;
                g_scanSid = 0;
                g_scanCloseOp = 0;
                g_scanServerOpenOp = 0;
                g_scanCloseRetrySent = false;
                if (g_prevCompare.minSellByItem.empty()) {
                    SnapshotCurrentScanToPrev();
                }
                SetWindowTextW(g_btnPause, L"Taramaya Devam Et");
                OpenOpportunitiesTab(hwnd);
            } else {
                HandoffUserOpenToScanResume(GetTickCount64());
                SetWindowTextW(g_btnPause, L"Taramayi Durdur");
                g_activeTab = 0;
                TabCtrl_SetCurSel(g_tabCtrl, 0);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                LayoutControls(rc.right - rc.left, rc.bottom - rc.top);
                RebuildActiveTab();
            }
        } else if (id == IDC_BTN_SHOW_ALL) {
            SetWindowTextW(g_searchEdit, L"");
            SetWindowTextW(g_maxPriceEdit, L"");
            g_menissahMode = false;
            SendMessageW(g_chkMenissah, BM_SETCHECK, BST_UNCHECKED, 0);
            RebuildActiveTab();
            if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
        } else if (id == IDC_CMB_SORT && code == CBN_SELCHANGE) {
            int selSort = static_cast<int>(SendMessageW(g_cmbSort, CB_GETCURSEL, 0, 0));
            if (g_activeTab <= 1) {
                if (selSort == 1) { g_sortCol = 8; g_sortAsc = true; }
                else if (selSort == 2) { g_sortCol = 8; g_sortAsc = false; }
                else if (selSort == 3) { g_sortCol = 4; g_sortAsc = true; }
                else { g_sortCol = 8; g_sortAsc = true; }
            } else {
                if (selSort == 1) { g_arbSortCol = 2; g_arbSortAsc = true; }
                else if (selSort == 2) { g_arbSortCol = 2; g_arbSortAsc = false; }
                else if (selSort == 3) { g_arbSortCol = 0; g_arbSortAsc = true; }
                else { g_arbSortCol = 6; g_arbSortAsc = false; }
            }
            RebuildActiveTab();
        } else if (id == IDC_BTN_WALK) {
            if (g_activeTab <= 1) {
                int sel = ListView_GetNextItem(g_listView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_rows.size())) {
                    StartWalkToSeller(g_rows[static_cast<size_t>(sel)].sellerId);
                }
            } else if (g_activeTab == 2) {
                int sel = ListView_GetNextItem(g_arbListView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_arbRows.size())) {
                    const auto& row = g_arbRows[static_cast<size_t>(sel)];
                    if (row.sellSid != 0 && ValidateOpportunitySide(row.sellSid, false)) {
                        StartWalkToSeller(row.sellSid);
                    }
                }
            } else {
                int sel = ListView_GetNextItem(g_misListView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_misRows.size())) {
                    const auto& row = g_misRows[static_cast<size_t>(sel)];
                    if (row.sellSid != 0 && ValidateOpportunitySide(row.sellSid, false)) {
                        StartWalkToSeller(row.sellSid);
                    }
                }
            }
        } else if (id == IDC_BTN_WALK_BUY) {
            if (g_activeTab <= 1) {
                int sel = ListView_GetNextItem(g_listView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_rows.size())) {
                    StartWalkToSeller(g_rows[static_cast<size_t>(sel)].sellerId);
                }
            } else if (g_activeTab == 2) {
                int sel = ListView_GetNextItem(g_arbListView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_arbRows.size())) {
                    const auto& row = g_arbRows[static_cast<size_t>(sel)];
                    if (row.buySid != 0) {
                        if (ValidateOpportunitySide(row.buySid, true)) StartWalkToSeller(row.buySid);
                    } else if (row.sellSid != 0 && ValidateOpportunitySide(row.sellSid, false)) {
                        StartWalkToSeller(row.sellSid);
                    }
                }
            }
        } else if (id == IDC_BTN_OPEN_MKT) {
            if (g_activeTab <= 1) {
                int sel = ListView_GetNextItem(g_listView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_rows.size())) {
                    OpenMerchantInGame(g_rows[static_cast<size_t>(sel)].sellerId);
                }
            } else if (g_activeTab == 2) {
                int sel = ListView_GetNextItem(g_arbListView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_arbRows.size())) {
                    const auto& row = g_arbRows[static_cast<size_t>(sel)];
                    if (row.sellSid != 0 && ValidateOpportunitySide(row.sellSid, false)) {
                        OpenMerchantInGame(row.sellSid);
                    }
                }
            } else {
                int sel = ListView_GetNextItem(g_misListView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_misRows.size())) {
                    const auto& row = g_misRows[static_cast<size_t>(sel)];
                    if (row.sellSid != 0 && ValidateOpportunitySide(row.sellSid, false)) {
                        OpenMerchantInGame(row.sellSid);
                    }
                }
            }
        } else if (id == IDC_BTN_OPEN_BUY) {
            if (g_activeTab <= 1) {
                int sel = ListView_GetNextItem(g_listView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_rows.size())) {
                    OpenMerchantInGame(g_rows[static_cast<size_t>(sel)].sellerId);
                }
            } else if (g_activeTab == 2) {
                int sel = ListView_GetNextItem(g_arbListView, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < static_cast<int>(g_arbRows.size())) {
                    const auto& row = g_arbRows[static_cast<size_t>(sel)];
                    if (row.buySid != 0) {
                        if (ValidateOpportunitySide(row.buySid, true)) OpenMerchantInGame(row.buySid);
                    } else if (row.sellSid != 0 && ValidateOpportunitySide(row.sellSid, false)) {
                        OpenMerchantInGame(row.sellSid);
                    }
                }
            }
        } else if (id == IDC_CHK_RADAR) {
            g_showRadar = (SendMessageW(g_chkRadar, BM_GETCHECK, 0, 0) == BST_CHECKED);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            LayoutControls(rc.right - rc.left, rc.bottom - rc.top);
        } else if (id == IDC_BTN_TOUR) {
            if (g_tourRecording) {
                g_tourRecording = false;
                g_tourRecHasHeading = false;
                g_tourRecHasPrev = false;
                if (g_hasMyPos) {
                    double endDist = g_userTourPoints.empty() ? 1e9 :
                        hypot(static_cast<double>(g_myX) - static_cast<double>(g_userTourPoints.back().x),
                              static_cast<double>(g_myZ) - static_cast<double>(g_userTourPoints.back().z));
                    if (g_userTourPoints.empty() || endDist >= 18.0) {
                        g_userTourPoints.push_back({ g_myX, g_myZ });
                    }
                }
                SaveTourPoints();
                if (g_btnTourRec) SetWindowTextW(g_btnTourRec, L"Rota Kaydet");
                if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
            }
            if (g_tourPhase != TourPhase::Off) {
                StopTour();
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Oto-Tur durduruldu.");
                UpdateStatusBar();
            } else if (g_userTourPoints.empty()) {
                const wchar_t* tourPrompt =
                    L"Oto-Tur icin once en az 1-2 tur noktasi ekleyin!\n\n"
                    L"1) Oyunda istediginiz noktaya gidip 'Nokta Ekle' butonuna basin,\n"
                    L"2) Veya Harita uzerinde Ctrl+Sol Tik ile nokta ekleyin.";
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Oto-Tur: Once 'Nokta Ekle' veya Haritada Ctrl+Tik ile nokta ekleyin.");
                if (g_statusBar) SendMessageW(g_statusBar, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(L"Oto-Tur: En az 1 tur noktasi ekleyin"));
                if (!g_isTestPipeMode) {
                    MessageBoxW(hwnd, tourPrompt, L"Oto-Tur - Nokta Gerekli", MB_OK | MB_ICONINFORMATION);
                }
            } else if (!g_pipeConnected.load() || !g_hasMyPos) {
                const wchar_t* tourErrMsg = !g_pipeConnected.load()
                    ? L"Oto-Tur: Proxy baglantisi bekleniyor..."
                    : L"Oto-Tur: Konum bekleniyor (oyunda 1 adim atin)";
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, tourErrMsg);
                if (g_statusBar) SendMessageW(g_statusBar, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(tourErrMsg));
            } else {
                StopWalking();
                g_tourActive = true;
                g_tourIdx = 0;
                g_tourDir = 1;
                g_tourPauseMidLeg = false;
                g_tourSnapCount = 0;
                g_tourLapCount = 0;
                g_tourLapStartTick = GetTickCount64();
                g_tourBubbleDoneTick = 0;
                g_tourWaitStart = GetTickCount64();
                g_lastMoveTick = 0;
                g_scanPaused = false;
                HandoffUserOpenToScanResume(GetTickCount64());
                for (auto& [msid, mm] : g_merchants) {
                    if (mm.active && !mm.scanned && !mm.busySkip && !mm.busyTemp) {
                        mm.failed = false;
                        mm.failX = 0;
                        mm.failZ = 0;
                        mm.hasFailPos = false;
                        mm.failCount = 0;
                        mm.triedAltSide = false;
                    }
                }
                if (g_btnPause) SetWindowTextW(g_btnPause, L"Taramayi Durdur");
                if (g_btnTour) SetWindowTextW(g_btnTour, L"Turu Durdur");
                bool closedLoop = IsTourClosedLoop(g_userTourPoints);
                size_t bestIdx = 0;
                double bestStartDist = 1e18;
                if (g_hasMyPos) {
                    for (size_t i = 0; i < g_userTourPoints.size(); ++i) {
                        double dx = static_cast<double>(g_userTourPoints[i].x) - static_cast<double>(g_myX);
                        double dz = static_cast<double>(g_userTourPoints[i].z) - static_cast<double>(g_myZ);
                        double d = hypot(dx, dz);
                        if (d < bestStartDist) {
                            bestStartDist = d;
                            bestIdx = i;
                        }
                    }
                }
                if (bestStartDist <= 30.0) {
                    uint64_t nowTour = GetTickCount64();
                    g_tourStartIdx = bestIdx;
                    g_tourIdx = bestIdx;
                    g_tourPhase = TourPhase::ScanningHere;
                    g_consecTimeouts = 0;
                    g_scanBackoffUntilTick = 0;
                    g_nextScanReadyTick = 0;
                    ReevaluateNearbyMerchants();
                    g_tourBubbleDoneTick = (g_scanQueue.empty() && g_scanPhase == ScanPhase::Idle) ? nowTour : 0;
                    if (g_radarInfoLbl) {
                        wchar_t tmsg[128]{};
                        swprintf_s(tmsg, L"Oto-Tur: Nokta %zu/%zu taraniyor...",
                            g_tourIdx + 1, g_userTourPoints.size());
                        SetWindowTextW(g_radarInfoLbl, tmsg);
                    }
                } else {
                    g_tourStartIdx = bestIdx;
                    g_tourIdx = bestIdx;
                    SyncEstPosToMyPos(GetTickCount64());
                    g_tourPhase = TourPhase::WalkingToWaypoint;
                    PlanWalkPath(g_myX, g_myZ, g_userTourPoints[g_tourIdx].x, g_userTourPoints[g_tourIdx].z, "START_TOUR");
                    g_walking = true;
                    g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                           static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                    g_walkLastProgressTick = GetTickCount64();
                    g_walkStuckCount = 0;
                    g_walkRecoveryStage = 0;
                    g_walkRecoverySubPhase = 0;
                    g_walkWStartTick = 0;
                    g_walkPulsePauseUntil = 0;
                    g_walkPostTurnCooldownUntil = 0;
                    g_walkWait06AfterTurn = false;
                    g_walkPrevMyX = g_myX;
                    g_walkPrevMyZ = g_myZ;
                    g_walkStuckFrozen = false;
                    g_walkLastProgressCheckTick = GetTickCount64();
                    g_walkApproachTapCooldownUntil = 0;
                    g_walkSteerState = WalkSteerState::AcquireHeading;
                    g_walkHeadingValid = false;
                    g_walkHasSample = false;
                    g_walkPendingCalib = false;
                    g_walkTurnWithW = false;
                    g_walkTurnErrSign = 1.0;
                    g_walkTurnEndTick = 0;
                    if (g_radarInfoLbl) {
                        wchar_t tmsg[128]{};
                        swprintf_s(tmsg, L"Oto-Tur (%s): Nokta %zu/%zu'e gidiliyor...",
                            closedLoop ? L"Dongu" : L"Ping-Pong", g_tourIdx + 1, g_userTourPoints.size());
                        SetWindowTextW(g_radarInfoLbl, tmsg);
                    }
                }
                FocusGameWindow();
                UpdateStatusBar();
            }
        } else if (id == IDC_BTN_TOUR_ADD) {
            if (!g_hasMyPos) {
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Nokta eklemek icin oyunda 1 adim atin (konum bekleniyor)");
            } else {
                AddUserTourPoint(g_myX, g_myZ);
            }
        } else if (id == IDC_BTN_TOUR_REC) {
            if (!g_tourRecording) {
                if (g_tourPhase != TourPhase::Off) StopTour();
                g_userTourPoints.clear();
                g_tourRecording = true;
                g_tourRecHasHeading = false;
                g_tourRecLastHeading = 0.0;
                g_tourRecHasPrev = false;
                g_tourRecPrevX = 0;
                g_tourRecPrevZ = 0;
                if (g_hasMyPos) {
                    ProcessTourRecordSample(g_userTourPoints, g_tourRecHasHeading, g_tourRecLastHeading,
                                            g_tourRecHasPrev, g_tourRecPrevX, g_tourRecPrevZ, g_myX, g_myZ);
                }
                if (g_btnTourRec) SetWindowTextW(g_btnTourRec, L"Kaydi Bitir");
                if (g_radarInfoLbl) {
                    wchar_t rmsg[160]{};
                    if (g_hasMyPos) {
                        swprintf_s(rmsg, L"Rota kaydi basladi (1. nokta: %u, %u). Yuruyun...", g_myX, g_myZ);
                    } else {
                        wcscpy_s(rmsg, L"Rota kaydi basladi. Oyunda yuruyun (konum bekleniyor)...");
                    }
                    SetWindowTextW(g_radarInfoLbl, rmsg);
                }
                if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
            } else {
                g_tourRecording = false;
                g_tourRecHasHeading = false;
                g_tourRecHasPrev = false;
                if (g_hasMyPos) {
                    double endDist = g_userTourPoints.empty() ? 1e9 :
                        hypot(static_cast<double>(g_myX) - static_cast<double>(g_userTourPoints.back().x),
                              static_cast<double>(g_myZ) - static_cast<double>(g_userTourPoints.back().z));
                    if (g_userTourPoints.empty() || endDist >= 18.0) {
                        g_userTourPoints.push_back({ g_myX, g_myZ });
                    }
                }
                SaveTourPoints();
                if (g_btnTourRec) SetWindowTextW(g_btnTourRec, L"Rota Kaydet");
                if (g_radarInfoLbl) {
                    wchar_t rmsg[160]{};
                    bool closed = IsTourClosedLoop(g_userTourPoints);
                    swprintf_s(rmsg, L"Rota kaydedildi: %zu nokta (%s)",
                        g_userTourPoints.size(), closed ? L"Kapali Dongu" : L"Ping-Pong");
                    SetWindowTextW(g_radarInfoLbl, rmsg);
                }
                if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
            }
        } else if (id == IDC_BTN_TOUR_AUTO) {
            if (g_tourRecording) {
                g_tourRecording = false;
                g_tourRecHasHeading = false;
                g_tourRecHasPrev = false;
                if (g_btnTourRec) SetWindowTextW(g_btnTourRec, L"Rota Kaydet");
            }
            if (g_tourPhase != TourPhase::Off) StopTour();
            std::vector<Waypoint> targets = CollectUncoveredTourTargets();
            if (targets.empty()) {
                for (const auto& [msid, mm] : g_merchants) {
                    (void)msid;
                    if (!mm.active || !mm.hasPos || mm.busySkip) continue;
                    if (mm.isBuying && !g_scanBuy) continue;
                    targets.push_back({ mm.posX, mm.posZ });
                }
            }
            if (targets.empty()) {
                if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Oto-Rota: Cevrede konumlu pazar yok.");
            } else {
                uint16_t sx = g_hasMyPos ? g_myX : targets[0].x;
                uint16_t sz = g_hasMyPos ? g_myZ : targets[0].z;
                BuildDynamicCoverRoute(targets, sx, sz, &g_navMap, kDynCoverRadiusRaw, g_userTourPoints);
                SaveTourPoints();
                if (g_radarInfoLbl) {
                    wchar_t amsg[160]{};
                    swprintf_s(amsg, L"Oto-Rota: %zu durak olusturuldu (%zu pazar, 0 gri). 'Oto-Tur' ile baslatin.",
                        g_userTourPoints.size(), targets.size());
                    SetWindowTextW(g_radarInfoLbl, amsg);
                }
                if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
            }
        } else if (id == IDC_BTN_TOUR_CLEAR) {
            ClearUserTourPoints();
        } else if (id == IDC_CHK_ALERT) {
            g_soundAlert = (SendMessageW(g_chkAlert, BM_GETCHECK, 0, 0) == BST_CHECKED);
        } else if (id == IDC_CMB_RADAR && code == CBN_SELCHANGE) {
            g_radarMode = static_cast<int>(SendMessageW(g_cmbRadar, CB_GETCURSEL, 0, 0));
            if (g_radarMode < 0 || g_radarMode > 2) g_radarMode = 0;
            if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
        } else if (id == IDC_CHK_AUTO) {
            g_autoFollow = (SendMessageW(g_chkAuto, BM_GETCHECK, 0, 0) == BST_CHECKED);
        } else if (id == IDC_CHK_BUY) {
            g_scanBuy = (SendMessageW(g_chkBuy, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (g_scanBuy) ReevaluateNearbyMerchants();
            UpdateStatusBar();
        } else if (id == IDC_CHK_MENISSAH) {
            g_menissahMode = (SendMessageW(g_chkMenissah, BM_GETCHECK, 0, 0) == BST_CHECKED);
            RebuildActiveTab();
        } else if (id == IDC_CHK_PROFIT) {
            g_onlyProfit = (SendMessageW(g_chkOnlyProfit, BM_GETCHECK, 0, 0) == BST_CHECKED);
            RebuildArbitrageView();
        } else if (id == IDC_BTN_SCAN_ALL) {
            g_scanPaused = false;
            HandoffUserOpenToScanResume(GetTickCount64());
            SetWindowTextW(g_btnPause, L"Taramayi Durdur");
            for (auto& [sid, m] : g_merchants) {
                if (m.active && !m.scanned) {
                    m.failed = false;
                    m.failX = 0;
                    m.failZ = 0;
                    m.hasFailPos = false;
                    m.busySkip = false;
                    m.busyTemp = false;
                    m.busyCount = 0;
                    m.busyStreak = 0;
                    m.lastBusyTick = 0;
                    m.failCount = 0;
                    if (ShouldQueueMerchant(m)) QueueSellerScan(sid);
                }
            }
            UpdateStatusBar();
        } else if (id == IDC_BTN_RESET) {
            const uint64_t nowReset = GetTickCount64();
            // Rotate current completed scan into g_prevScanMinSell before clearing for the new scan
            g_arbFirstSeen.clear();
            g_misFirstSeen.clear();
            SnapshotCurrentScanToPrev();
            bool needResetCloseWait = false;
            uint8_t resetCloseOp = 0;
            uint64_t resetCloseDelay = 420ULL;
            if (g_scanPhase == ScanPhase::WaitMerchantReply) {
                SendPipeHex("68 08");
                SendPipeHex("68 27");
                resetCloseOp = (g_scanServerOpenOp == 0x23) ? 0x27 : 0x08;
                needResetCloseWait = true;
                resetCloseDelay = (resetCloseOp == 0x27) ? 700ULL : 420ULL;
            } else if (g_scanPhase == ScanPhase::WaitCloseConfirm) {
                resetCloseOp = (g_scanCloseOp != 0) ? g_scanCloseOp : ((g_scanServerOpenOp == 0x23) ? 0x27 : 0x08);
                needResetCloseWait = true;
                resetCloseDelay = (resetCloseOp == 0x27) ? 700ULL : 420ULL;
            } else if (g_scanServerOpenOp != 0) {
                resetCloseOp = (g_scanServerOpenOp == 0x23) ? 0x27 : 0x08;
                SendPipeHex(resetCloseOp == 0x27 ? "68 27" : "68 08");
                needResetCloseWait = true;
                resetCloseDelay = (resetCloseOp == 0x27) ? 700ULL : 420ULL;
            } else if (g_userServerOpenOp != 0) {
                resetCloseOp = (g_userServerOpenOp == 0x23) ? 0x27 : 0x08;
                SendPipeHex(resetCloseOp == 0x27 ? "68 27" : "68 08");
                needResetCloseWait = true;
                resetCloseDelay = (resetCloseOp == 0x27) ? 700ULL : 420ULL;
            } else if (g_userOpenSid != 0) {
                resetCloseOp = g_userOpenInFlightBuy ? 0x27 : 0x08;
                SendPipeHex(resetCloseOp == 0x27 ? "68 27" : "68 08");
                needResetCloseWait = true;
                resetCloseDelay = (resetCloseOp == 0x27) ? 700ULL : 420ULL;
            } else if (g_pendingUserOpenSid != 0 && g_pendingUserOpenWaitClose) {
                resetCloseOp = (g_pendingUserOpenCloseOp != 0) ? g_pendingUserOpenCloseOp : 0x08;
                needResetCloseWait = true;
                resetCloseDelay = (resetCloseOp == 0x27) ? 700ULL : 420ULL;
            }
            g_scanPaused = false;
            SetWindowTextW(g_btnPause, L"Taramayi Durdur");
            g_scanQueue.clear();
            g_inQueue.clear();
            g_scanPhase = needResetCloseWait ? ScanPhase::WaitCloseConfirm : ScanPhase::Idle;
            g_scanSid = 0;
            g_scanCloseOp = needResetCloseWait ? resetCloseOp : 0;
            g_scanServerOpenOp = needResetCloseWait ? ((resetCloseOp == 0x27) ? 0x23 : 0x05) : 0;
            g_scanCloseRetrySent = false;
            g_scanCloseDelayMs = static_cast<uint32_t>(resetCloseDelay);
            if (needResetCloseWait) g_scanStepTick = nowReset;
            g_userServerOpenOp = 0;
            g_userServerOpenSid = 0;
            g_userOpenSid = 0;
            g_userOpenInFlightBuy = false;
            g_pendingUserOpenSid = 0;
            g_pendingUserOpenStage = PendingUserOpenStage::None;
            g_pendingUserOpenWaitClose = false;
            g_pendingUserOpenCloseOp = 0;
            g_pendingUserOpenCloseRetrySent = false;
            g_pendingUserOpenStartTick = 0;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
            g_selSellSid = 0;
            g_selBuySid = 0;
            g_consecTimeouts = 0;
            g_scanBackoffUntilTick = 0;
            g_nextScanReadyTick = 0;
            StopWalking();
            if (g_tourPhase != TourPhase::Off) {
                g_tourPhase = TourPhase::ScanningHere;
                g_tourWaitStart = GetTickCount64();
                g_tourBubbleDoneTick = 0;
            }
            for (auto& [sid, m] : g_merchants) {
                if (m.active) {
                    m.scanned = false;
                    m.bannerUnchanged = false;
                    m.hasAlert = false;
                    m.hasOpportunity = false;
                    m.failed = false;
                    m.failX = 0;
                    m.failZ = 0;
                    m.hasFailPos = false;
                    m.busySkip = false;
                    m.busyTemp = false;
                    m.triedAltSide = false;
                    m.failCount = 0;
                    m.busyCount = 0;
                    m.busyStreak = 0;
                    m.lastBusyTick = 0;
                    if (ShouldQueueMerchant(m)) QueueSellerScan(sid);
                }
            }
            RebuildActiveTab();
        } else if (id == IDC_BTN_MIS_SAVE) {
            HandleSnapshotSaveClick(hwnd, true);
        } else if (id == IDC_BTN_MIS_HIDE_GRP) {
            HideSelectedMispricedGroup();
        } else if (id == IDC_BTN_MIS_CLR_IGN) {
            if (g_misIgnoredGroups.empty()) {
                if (g_lblMisSlot) SetWindowTextW(g_lblMisSlot, L"Gizli item grubu yok (Sag tik veya 'Grubu Gizle' ile ekleyin).");
            } else if (g_isTestPipeMode) {
                ClearMispricedIgnores();
                if (g_lblMisSlot) SetWindowTextW(g_lblMisSlot, L"Tum gizli item gruplari temizlendi.");
            } else {
                HMENU menu = CreatePopupMenu();
                constexpr UINT kCmdBase = 41000;
                constexpr UINT kCmdClearAll = 42000;
                for (size_t i = 0; i < g_misIgnoredGroups.size() && i < 900; ++i) {
                    std::wstring itemTxt = L"Geri Al: " + Utf8ToWide(g_misIgnoredGroups[i]);
                    AppendMenuW(menu, MF_STRING, kCmdBase + static_cast<UINT>(i), itemTxt.c_str());
                }
                if (g_misIgnoredGroups.size() > 900) {
                    wchar_t moreTxt[96]{};
                    swprintf_s(moreTxt, L"... (+%zu daha, tumunu temizlemek icin asagiyi kullanin)", g_misIgnoredGroups.size() - 900);
                    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, moreTxt);
                }
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                wchar_t clrTxt[64]{};
                swprintf_s(clrTxt, L"Tum Gizli Gruplari Temizle (%zu)", g_misIgnoredGroups.size());
                AppendMenuW(menu, MF_STRING, kCmdClearAll, clrTxt);
                RECT br{};
                GetWindowRect(g_btnMisClrIgn, &br);
                UINT chosen = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN,
                    br.left, br.bottom, 0, hwnd, nullptr));
                DestroyMenu(menu);
                if (chosen == kCmdClearAll) {
                    ClearMispricedIgnores();
                    if (g_lblMisSlot) SetWindowTextW(g_lblMisSlot, L"Tum gizli item gruplari temizlendi.");
                } else if (chosen >= kCmdBase && (chosen - kCmdBase) < g_misIgnoredGroups.size()) {
                    std::string restored = g_misIgnoredGroups[chosen - kCmdBase];
                    RemoveMispricedIgnoreEntry(restored);
                    if (g_lblMisSlot) {
                        std::wstring rmsg = L"Grup geri alindi: " + Utf8ToWide(restored);
                        SetWindowTextW(g_lblMisSlot, rmsg.c_str());
                    }
                }
            }
        } else if (id == IDC_BTN_SAVE_JSON) {
            if (SavePazarJsonAtomic()) {
                MessageBoxW(hwnd, L"pazar_data.json kaydedildi.", L"KO4FUN Pazar SC", MB_OK | MB_ICONINFORMATION);
            } else {
                MessageBoxW(hwnd, L"pazar_data.json kaydedilemedi!", L"Hata", MB_OK | MB_ICONERROR);
            }
        }
        return 0;
    }
    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<LPNMHDR>(lp);
        if (nm->idFrom == IDC_TAB_MAIN && nm->code == TCN_SELCHANGE) {
            g_activeTab = TabCtrl_GetCurSel(g_tabCtrl);
            g_selSellSid = 0;
            g_selBuySid = 0;
            RECT rc{};
            GetClientRect(hwnd, &rc);
            LayoutControls(rc.right - rc.left, rc.bottom - rc.top);
            RebuildActiveTab();
            if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
            return 0;
        }
        if (nm->idFrom == IDC_ARB_LISTVIEW && nm->code == NM_CUSTOMDRAW) {
            auto* cd = reinterpret_cast<LPNMLVCUSTOMDRAW>(lp);
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                int idx = static_cast<int>(cd->nmcd.dwItemSpec);
                uint64_t firstSeen = 0;
                int64_t profit = 0;
                if (idx >= 0 && idx < static_cast<int>(g_arbRows.size())) {
                    firstSeen = g_arbRows[static_cast<size_t>(idx)].firstSeenTick;
                    profit = g_arbRows[static_cast<size_t>(idx)].profit;
                }
                uint64_t nowGlow = GetTickCount64();
                if (firstSeen != 0 && nowGlow >= firstSeen && (nowGlow - firstSeen) < g_newRowGlowMs) {
                    bool brightPhase = (((nowGlow - firstSeen) / 350ULL) % 2ULL) == 0ULL;
                    cd->clrTextBk = brightPhase ? RGB(255, 200, 35) : RGB(255, 240, 130);
                    cd->clrText = RGB(12, 12, 12);
                    if (g_boldFont) SelectObject(cd->nmcd.hdc, g_boldFont);
                    return CDRF_NEWFONT;
                }
                if (g_font) SelectObject(cd->nmcd.hdc, g_font);
                cd->clrText = GetSysColor(COLOR_WINDOWTEXT);
                cd->clrTextBk = (profit > 0) ? RGB(235, 248, 255) : GetSysColor(COLOR_WINDOW);
                return CDRF_NEWFONT;
            }
            return CDRF_DODEFAULT;
        }
        if (nm->idFrom == IDC_ARB_LISTVIEW && nm->code == LVN_GETDISPINFOW) {
            auto* di = reinterpret_cast<NMLVDISPINFOW*>(lp);
            int idx = di->item.iItem;
            if ((di->item.mask & LVIF_TEXT) && idx >= 0 && idx < static_cast<int>(g_arbRows.size())) {
                const auto& r = g_arbRows[static_cast<size_t>(idx)];
                std::wstring txt;
                switch (di->item.iSubItem) {
                case 0: txt = Utf8ToWide(r.itemName); break;
                case 1: txt = Utf8ToWide(r.kind); break;
                case 2: txt = Utf8ToWide(FormatCommas(r.minSell)); break;
                case 3: txt = Utf8ToWide(r.sellLabel); break;
                case 4: txt = Utf8ToWide(FormatCommas(r.maxBuy)); break;
                case 5: txt = Utf8ToWide(r.buyLabel); break;
                case 6: {
                    std::wstring sign = (r.profit >= 0) ? L"+" : L"-";
                    uint64_t absP = (r.profit >= 0) ? static_cast<uint64_t>(r.profit)
                        : (r.profit == INT64_MIN ? (static_cast<uint64_t>(INT64_MAX) + 1ULL) : static_cast<uint64_t>(-r.profit));
                    txt = sign + Utf8ToWide(FormatCommas(absP));
                    if (absP >= 1000000ULL) {
                        wchar_t sb[24]{};
                        swprintf_s(sb, L" (%.1fM)", static_cast<double>(absP) / 1000000.0);
                        txt += sb;
                    } else if (absP >= 100000ULL) {
                        wchar_t sb[24]{};
                        swprintf_s(sb, L" (%.0fK)", static_cast<double>(absP) / 1000.0);
                        txt += sb;
                    }
                    break;
                }
                case 7: {
                    wchar_t pb[24]{};
                    swprintf_s(pb, L"%.1f%%", r.profitPct);
                    txt = pb;
                    break;
                }
                case 8: {
                    wchar_t cb[32]{};
                    swprintf_s(cb, L"%zu / %zu", r.sellCount, r.buyCount);
                    txt = cb;
                    break;
                }
                }
                if (di->item.pszText && di->item.cchTextMax > 0) {
                    wcsncpy_s(di->item.pszText, static_cast<size_t>(di->item.cchTextMax), txt.c_str(), _TRUNCATE);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_ARB_LISTVIEW && nm->code == LVN_COLUMNCLICK) {
            auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lp);
            if (g_arbSortCol == nmlv->iSubItem) g_arbSortAsc = !g_arbSortAsc;
            else { g_arbSortCol = nmlv->iSubItem; g_arbSortAsc = (nmlv->iSubItem <= 5); }
            RebuildArbitrageView();
            return 0;
        }
        if (nm->idFrom == IDC_ARB_LISTVIEW && nm->code == NM_DBLCLK) {
            auto* ia = reinterpret_cast<LPNMITEMACTIVATE>(lp);
            if (ia->iItem >= 0 && ia->iItem < static_cast<int>(g_arbRows.size())) {
                uint16_t sid = g_arbRows[static_cast<size_t>(ia->iItem)].sellSid;
                if (sid != 0 && ValidateOpportunitySide(sid, false)) {
                    auto mit = g_merchants.find(sid);
                    if (mit != g_merchants.end() && g_hasMyPos && mit->second.hasPos && SellerDistSq(mit->second) <= 40u * 40u) {
                        OpenMerchantInGame(sid);
                    } else {
                        StartWalkToSeller(sid);
                    }
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_ARB_LISTVIEW && nm->code == LVN_ITEMCHANGED) {
            auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lp);
            if ((nmlv->uChanged & LVIF_STATE) && (nmlv->uNewState & LVIS_SELECTED)) {
                int idx = nmlv->iItem;
                if (idx >= 0 && idx < static_cast<int>(g_arbRows.size())) {
                    g_selSellSid = g_arbRows[static_cast<size_t>(idx)].sellSid;
                    g_selBuySid = g_arbRows[static_cast<size_t>(idx)].buySid;
                    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_ARB_LISTVIEW && nm->code == LVN_KEYDOWN) {
            auto* kd = reinterpret_cast<LPNMLVKEYDOWN>(lp);
            int sel = ListView_GetNextItem(g_arbListView, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < static_cast<int>(g_arbRows.size())) {
                uint16_t sid = g_arbRows[static_cast<size_t>(sel)].sellSid;
                if (sid != 0 && ValidateOpportunitySide(sid, false)) {
                    if (kd->wVKey == VK_RETURN) StartWalkToSeller(sid);
                    else if (kd->wVKey == VK_SPACE) OpenMerchantInGame(sid);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_MIS_LISTVIEW && nm->code == NM_CUSTOMDRAW) {
            auto* cd = reinterpret_cast<LPNMLVCUSTOMDRAW>(lp);
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                int idx = static_cast<int>(cd->nmcd.dwItemSpec);
                uint64_t firstSeen = 0;
                bool isFair = false;
                if (idx >= 0 && idx < static_cast<int>(g_misRows.size())) {
                    const auto& row = g_misRows[static_cast<size_t>(idx)];
                    firstSeen = row.firstSeenTick;
                    isFair = IsFairDealRow(row);
                }
                uint64_t nowGlow = GetTickCount64();
                if (firstSeen != 0 && nowGlow >= firstSeen && (nowGlow - firstSeen) < g_newRowGlowMs) {
                    bool brightPhase = (((nowGlow - firstSeen) / 350ULL) % 2ULL) == 0ULL;
                    cd->clrTextBk = brightPhase ? RGB(255, 200, 35) : RGB(255, 240, 130);
                    cd->clrText = RGB(12, 12, 12);
                    if (g_boldFont) SelectObject(cd->nmcd.hdc, g_boldFont);
                    return CDRF_NEWFONT;
                }
                if (g_font) SelectObject(cd->nmcd.hdc, g_font);
                cd->clrText = GetSysColor(COLOR_WINDOWTEXT);
                cd->clrTextBk = isFair ? RGB(215, 238, 255) : RGB(215, 250, 220);
                return CDRF_NEWFONT;
            }
            return CDRF_DODEFAULT;
        }
        if (nm->idFrom == IDC_MIS_LISTVIEW && nm->code == LVN_GETDISPINFOW) {
            auto* di = reinterpret_cast<NMLVDISPINFOW*>(lp);
            int idx = di->item.iItem;
            if ((di->item.mask & LVIF_TEXT) && idx >= 0 && idx < static_cast<int>(g_misRows.size())) {
                const auto& r = g_misRows[static_cast<size_t>(idx)];
                std::wstring txt;
                switch (di->item.iSubItem) {
                case 0: txt = Utf8ToWide(r.itemName); break;
                case 1: txt = Utf8ToWide(FormatCommas(r.prevPrice)); break;
                case 2: txt = Utf8ToWide(FormatCommas(r.curPrice)); break;
                case 3: {
                    uint64_t absD = (r.diff >= 0) ? static_cast<uint64_t>(r.diff)
                        : (r.diff == INT64_MIN ? (static_cast<uint64_t>(INT64_MAX) + 1ULL) : static_cast<uint64_t>(-r.diff));
                    txt = Utf8ToWide(FormatCommas(absD));
                    if (absD >= 1000000ULL) {
                        wchar_t sb[24]{};
                        swprintf_s(sb, L" (%.1fM)", static_cast<double>(absD) / 1000000.0);
                        txt += sb;
                    } else if (absD >= 100000ULL) {
                        wchar_t sb[24]{};
                        swprintf_s(sb, L" (%.0fK)", static_cast<double>(absD) / 1000.0);
                        txt += sb;
                    }
                    break;
                }
                case 4: {
                    wchar_t pb[24]{};
                    swprintf_s(pb, L"-%.1f%%", r.dropPct);
                    txt = pb;
                    break;
                }
                case 5: txt = Utf8ToWide(r.sellLabel); break;
                }
                if (di->item.pszText && di->item.cchTextMax > 0) {
                    wcsncpy_s(di->item.pszText, static_cast<size_t>(di->item.cchTextMax), txt.c_str(), _TRUNCATE);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_MIS_LISTVIEW && nm->code == LVN_COLUMNCLICK) {
            auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lp);
            if (g_misSortCol == nmlv->iSubItem) g_misSortAsc = !g_misSortAsc;
            else { g_misSortCol = nmlv->iSubItem; g_misSortAsc = (nmlv->iSubItem == 0 || nmlv->iSubItem == 5); }
            RebuildMispricedView();
            return 0;
        }
        if (nm->idFrom == IDC_MIS_LISTVIEW && nm->code == NM_DBLCLK) {
            auto* ia = reinterpret_cast<LPNMITEMACTIVATE>(lp);
            if (ia->iItem >= 0 && ia->iItem < static_cast<int>(g_misRows.size())) {
                uint16_t sid = g_misRows[static_cast<size_t>(ia->iItem)].sellSid;
                if (sid != 0 && ValidateOpportunitySide(sid, false)) {
                    auto mit = g_merchants.find(sid);
                    if (mit != g_merchants.end() && g_hasMyPos && mit->second.hasPos && SellerDistSq(mit->second) <= 40u * 40u) {
                        OpenMerchantInGame(sid);
                    } else {
                        StartWalkToSeller(sid);
                    }
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_MIS_LISTVIEW && nm->code == LVN_ITEMCHANGED) {
            auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lp);
            if ((nmlv->uChanged & LVIF_STATE) && (nmlv->uNewState & LVIS_SELECTED)) {
                int idx = nmlv->iItem;
                if (idx >= 0 && idx < static_cast<int>(g_misRows.size())) {
                    g_selSellSid = g_misRows[static_cast<size_t>(idx)].sellSid;
                    g_selBuySid = 0;
                    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_MIS_LISTVIEW && nm->code == NM_RCLICK) {
            auto* ia = reinterpret_cast<LPNMITEMACTIVATE>(lp);
            int idx = ia->iItem;
            if (idx < 0) idx = ListView_GetNextItem(g_misListView, -1, LVNI_SELECTED);
            if (idx >= 0 && idx < static_cast<int>(g_misRows.size()) && !g_isTestPipeMode) {
                uint32_t itemId = g_misRows[static_cast<size_t>(idx)].itemId;
                std::string name = g_misRows[static_cast<size_t>(idx)].itemName;
                std::string grpDisp = ExtractItemGroupDisplay(itemId, name);
                std::string grpKey = NormalizeIgnoreKey(grpDisp);

                std::string firstWord;
                size_t sp = grpDisp.find(' ');
                if (sp != std::string::npos && sp >= 3) {
                    firstWord = grpDisp.substr(0, sp);
                }

                HMENU menu = CreatePopupMenu();
                std::wstring m1 = L"Grubu Gizle: " + Utf8ToWide(grpDisp) + L" (tum +/Reb)";
                AppendMenuW(menu, MF_STRING, 1, m1.c_str());
                if (!firstWord.empty()) {
                    std::wstring m2 = L"Aileyi Gizle: *" + Utf8ToWide(firstWord) + L"* (iceren tum esyalar)";
                    AppendMenuW(menu, MF_STRING, 2, m2.c_str());
                }
                wchar_t m3[96]{};
                swprintf_s(m3, L"Sadece Bu Item ID'yi Gizle (#%u)", itemId);
                AppendMenuW(menu, MF_STRING, 3, m3);
                if (!g_misIgnoredGroups.empty()) {
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    wchar_t m4[64]{};
                    swprintf_s(m4, L"Tum Gizli Gruplari Temizle (%zu)", g_misIgnoredGroups.size());
                    AppendMenuW(menu, MF_STRING, 4, m4);
                }
                POINT pt{};
                GetCursorPos(&pt);
                UINT chosen = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN,
                    pt.x, pt.y, 0, hwnd, nullptr));
                DestroyMenu(menu);
                if (chosen == 1) {
                    AddMispricedIgnoreEntry(grpKey);
                    if (g_lblMisSlot) {
                        std::wstring imsg = L"Grup gizlendi: " + Utf8ToWide(grpDisp);
                        SetWindowTextW(g_lblMisSlot, imsg.c_str());
                    }
                } else if (chosen == 2 && !firstWord.empty()) {
                    std::string wc = "*" + NormalizeIgnoreKey(firstWord) + "*";
                    AddMispricedIgnoreEntry(wc);
                    if (g_lblMisSlot) {
                        std::wstring imsg = L"Aile gizlendi: " + Utf8ToWide(wc);
                        SetWindowTextW(g_lblMisSlot, imsg.c_str());
                    }
                } else if (chosen == 3) {
                    char idKey[32]{};
                    snprintf(idKey, sizeof(idKey), "id:%u", itemId);
                    AddMispricedIgnoreEntry(idKey);
                    if (g_lblMisSlot) {
                        wchar_t imsg[128]{};
                        swprintf_s(imsg, L"Item gizlendi: #%u", itemId);
                        SetWindowTextW(g_lblMisSlot, imsg);
                    }
                } else if (chosen == 4) {
                    ClearMispricedIgnores();
                    if (g_lblMisSlot) SetWindowTextW(g_lblMisSlot, L"Tum gizli item gruplari temizlendi.");
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_MIS_LISTVIEW && nm->code == LVN_KEYDOWN) {
            auto* kd = reinterpret_cast<LPNMLVKEYDOWN>(lp);
            int sel = ListView_GetNextItem(g_misListView, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < static_cast<int>(g_misRows.size())) {
                if (kd->wVKey == VK_DELETE) {
                    HideSelectedMispricedGroup();
                    return 0;
                }
                uint16_t sid = g_misRows[static_cast<size_t>(sel)].sellSid;
                if (sid != 0 && ValidateOpportunitySide(sid, false)) {
                    if (kd->wVKey == VK_RETURN) StartWalkToSeller(sid);
                    else if (kd->wVKey == VK_SPACE) OpenMerchantInGame(sid);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_LISTVIEW && nm->code == LVN_GETDISPINFOW) {
            auto* di = reinterpret_cast<NMLVDISPINFOW*>(lp);
            int idx = di->item.iItem;
            if ((di->item.mask & LVIF_TEXT) && idx >= 0 && idx < static_cast<int>(g_rows.size())) {
                const auto& r = g_rows[static_cast<size_t>(idx)];
                std::wstring txt;
                switch (di->item.iSubItem) {
                case 0: txt = Utf8ToWide(r.sellerLabel); break;
                case 1: txt = Utf8ToWide(r.side); break;
                case 2: txt = Utf8ToWide(r.status); break;
                case 3: txt = std::to_wstring(r.slot); break;
                case 4: txt = Utf8ToWide(r.itemName); break;
                case 5: txt = std::to_wstring(r.itemId); break;
                case 6: txt = std::to_wstring(r.count); break;
                case 7: txt = std::to_wstring(r.durability); break;
                case 8: txt = Utf8ToWide(FormatCommas(r.price)); break;
                case 9: {
                    wchar_t dbuf[24]{};
                    if (r.dist >= 0.0) swprintf_s(dbuf, L"%.1f", r.dist);
                    else wcscpy_s(dbuf, L"-");
                    txt = dbuf;
                    break;
                }
                case 10: txt = Utf8ToWide(r.updatedAt); break;
                }
                if (di->item.pszText && di->item.cchTextMax > 0) {
                    wcsncpy_s(di->item.pszText, static_cast<size_t>(di->item.cchTextMax), txt.c_str(), _TRUNCATE);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_LISTVIEW && nm->code == LVN_COLUMNCLICK) {
            auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lp);
            if (g_sortCol == nmlv->iSubItem) g_sortAsc = !g_sortAsc;
            else { g_sortCol = nmlv->iSubItem; g_sortAsc = true; }
            RebuildListView();
        }
        if (nm->idFrom == IDC_LISTVIEW && nm->code == NM_DBLCLK) {
            auto* ia = reinterpret_cast<LPNMITEMACTIVATE>(lp);
            if (ia->iItem >= 0 && ia->iItem < static_cast<int>(g_rows.size())) {
                uint16_t sid = g_rows[static_cast<size_t>(ia->iItem)].sellerId;
                auto mit = g_merchants.find(sid);
                if (mit != g_merchants.end() && g_hasMyPos && mit->second.hasPos && SellerDistSq(mit->second) <= 40u * 40u) {
                    OpenMerchantInGame(sid);
                } else {
                    StartWalkToSeller(sid);
                }
            }
        }
        if (nm->idFrom == IDC_LISTVIEW && nm->code == LVN_ITEMCHANGED) {
            auto* nmlv = reinterpret_cast<LPNMLISTVIEW>(lp);
            if ((nmlv->uChanged & LVIF_STATE) && (nmlv->uNewState & LVIS_SELECTED)) {
                int idx = nmlv->iItem;
                if (idx >= 0 && idx < static_cast<int>(g_rows.size())) {
                    const auto& r = g_rows[static_cast<size_t>(idx)];
                    if (r.side == "BUY") { g_selBuySid = r.sellerId; g_selSellSid = 0; }
                    else { g_selSellSid = r.sellerId; g_selBuySid = 0; }
                    if (g_radarHwnd) InvalidateRect(g_radarHwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        if (nm->idFrom == IDC_LISTVIEW && nm->code == LVN_KEYDOWN) {
            auto* kd = reinterpret_cast<LPNMLVKEYDOWN>(lp);
            int sel = ListView_GetNextItem(g_listView, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < static_cast<int>(g_rows.size())) {
                uint16_t sid = g_rows[static_cast<size_t>(sel)].sellerId;
                if (kd->wVKey == VK_RETURN) StartWalkToSeller(sid);
                else if (kd->wVKey == VK_SPACE) OpenMerchantInGame(sid);
            }
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_SCAN) {
            uint64_t now = GetTickCount64();
            if (g_pendingUserOpenSid != 0) {
                PumpPendingUserOpen(now);
            }
            if (g_userOpenSid != 0 && g_userOpenSentTick != 0 && now >= g_userOpenSentTick &&
                (now - g_userOpenSentTick >= 3000ULL)) {
                g_userOpenSid = 0;
                g_userOpenInFlightBuy = false;
                g_userOpenRetryCount = 0;
                g_userOpenTriedAlt = false;
                g_userOpenPostStopPending = false;
                g_userOpenSentTick = 0;
            }
            if (!g_pipeConnected.load() || g_scanPaused) {
                g_scanPhase = ScanPhase::Idle;
                g_scanSid = 0;
            } else if (g_scanPhase == ScanPhase::Idle && g_pendingUserOpenSid == 0 && g_userOpenSid == 0) {
                if ((g_autoFollow || g_tourPhase != TourPhase::Off) && (now - g_lastRetrySweepTick >= 2000)) {
                    g_lastRetrySweepTick = now;
                    bool queuedAny = false;
                    for (auto& [sid, m] : g_merchants) {
                        if (!m.active || m.scanned) continue;
                        if (ShouldQueueMerchant(m)) {
                            m.failed = false;
                            QueueSellerScan(sid);
                            queuedAny = true;
                        }
                    }
                    if (queuedAny) UpdateStatusBar();
                }
                if (!g_scanQueue.empty()) PruneScanQueue();
                if (IsActivelyMovingForScan(now)) {
                    // Wait until movement pauses/stops so server does not reject merchant open with 00
                } else if (now < g_scanBackoffUntilTick || now < g_nextScanReadyTick) {
                    // Humanized micro-jitter / adaptive timeout backoff
                } else if (!g_scanQueue.empty()) {
                    if (g_scanServerOpenOp != 0) {
                        bool wasBuyOpen = (g_scanServerOpenOp == 0x23);
                        SendPipeHex(wasBuyOpen ? "68 27" : "68 08");
                        g_scanCloseOp = wasBuyOpen ? 0x27 : 0x08;
                        g_scanCloseRetrySent = false;
                        g_scanPhase = ScanPhase::WaitCloseConfirm;
                        g_scanCloseDelayMs = wasBuyOpen ? NextJitterMs(650, 750) : NextJitterMs(380, 460);
                        g_scanStepTick = now;
                    } else {
                        g_tourBubbleDoneTick = 0;
                        uint16_t sid = PopNearestFromQueue();
                        if (sid != 0) {
                            auto& m = g_merchants[sid];
                            if (!ShouldQueueMerchant(m)) {
                                UpdateStatusBar();
                            } else {
                                char hex[32]{};
                                snprintf(hex, sizeof(hex), "22 %02X %02X 01", sid & 0xFF, (sid >> 8) & 0xFF);
                                SendPipeHex(hex);

                                g_scanSid = sid;
                                g_scanPhase = ScanPhase::WaitTargetSettle;
                                g_scanSettleDelayMs = g_fastTargetMode
                                    ? NextJitterMs(kFastTargetSettleMinMs, kFastTargetSettleMaxMs)
                                    : NextJitterMs(kTargetSettleMinMs, kTargetSettleMaxMs);
                                g_scanStepTick = now;
                                UpdateStatusBar();
                            }
                        }
                    }
                } else if (g_tourPhase == TourPhase::ScanningHere) {
                    bool waitRetryHere = false;
                    for (auto& [msid, mm] : g_merchants) {
                        if (!mm.active || mm.scanned || mm.busySkip) continue;
                        if (mm.isBuying && !g_scanBuy) continue;
                        bool inRangeHere = (!g_hasMyPos || (mm.hasPos && SellerDistSq(mm) <= g_maxScanDistSq));
                        if (!inRangeHere) continue;
                        bool canRetryFailHere = (mm.failed && mm.failCount < 2 && HasMovedSinceFail(mm));
                        if (canRetryFailHere && (now - mm.lastFailTick >= 1500ULL)) {
                            mm.failed = false;
                        }
                        if (ShouldQueueMerchant(mm)) {
                            mm.failed = false;
                            QueueSellerScan(msid);
                            g_tourBubbleDoneTick = 0;
                        } else if (canRetryFailHere ||
                                   (mm.busyTemp && mm.busyCount < 2 &&
                                    (mm.lastFailTick + 10000ULL <= g_tourWaitStart + kTourBusyWaitMs) &&
                                    (now - g_tourWaitStart < kTourBusyWaitMs))) {
                            waitRetryHere = true;
                        }
                    }
                    if (!g_scanQueue.empty() || g_scanPhase != ScanPhase::Idle || waitRetryHere) {
                        g_tourBubbleDoneTick = 0;
                    } else {
                        if (g_tourBubbleDoneTick == 0) g_tourBubbleDoneTick = now;
                        if (now - g_tourBubbleDoneTick >= 80) {
                            g_tourBubbleDoneTick = 0;
                            RebuildMispricedView();
                            RebuildArbitrageView();
                            if (g_userTourPoints.empty()) {
                                StopTour();
                            } else {
                                bool wrappedThisStep = false;
                                std::wstring lapSummary;
                                if (g_tourInDetour) {
                                    ++g_tourDetoursVisitedLap;
                                    ++g_tourDetourIdx;
                                    if (g_tourDetourIdx >= g_tourDynDetours.size()) {
                                        g_tourInDetour = false;
                                        g_tourDynDetours.clear();
                                        g_tourDetourIdx = 0;
                                        FinishTourLapReset();
                                    }
                                } else if (g_tourPauseMidLeg) {
                                    g_tourPauseMidLeg = false;
                                } else {
                                    bool closedLoop = IsTourClosedLoop(g_userTourPoints);
                                    bool wrapped = false;
                                    size_t nextIdx = NextTourStep(g_tourIdx, g_tourDir, g_userTourPoints.size(), closedLoop, wrapped);
                                    if (closedLoop) {
                                        size_t wrapTarget = (g_tourStartIdx < g_userTourPoints.size()) ? g_tourStartIdx : 0;
                                        wrapped = (nextIdx == wrapTarget);
                                    }
                                    g_tourIdx = nextIdx;
                                    if (wrapped) {
                                        std::vector<Waypoint> uncovered = CollectUncoveredTourTargets();
                                        if (!uncovered.empty() && g_hasMyPos) {
                                            BuildDynamicCoverRoute(uncovered, g_myX, g_myZ, &g_navMap, kDynCoverRadiusRaw, g_tourDynDetours);
                                            if (!g_tourDynDetours.empty()) {
                                                g_tourInDetour = true;
                                                g_tourDetourIdx = 0;
                                            }
                                        }
                                        wrappedThisStep = true;
                                        CompleteTourLapWrap(now, g_tourDynDetours.size(), lapSummary, g_tourInDetour);
                                    }
                                }
                                g_tourPhase = TourPhase::WalkingToWaypoint;
                                const Waypoint& walkGoal = (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size())
                                    ? g_tourDynDetours[g_tourDetourIdx] : g_userTourPoints[g_tourIdx];
                                PlanWalkPath(g_myX, g_myZ, walkGoal.x, walkGoal.z, "SCAN_DONE_NEXT");
                                g_walking = true;
                                g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                                       static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                                g_walkLastProgressTick = now;
                                g_walkStuckCount = 0;
                                g_walkRecoveryStage = 0;
                                g_walkRecoverySubPhase = 0;
                                g_walkWStartTick = 0;
                                g_walkPulsePauseUntil = 0;
                                g_walkPostTurnCooldownUntil = 0;
                                g_walkWait06AfterTurn = false;
                                g_walkPrevMyX = g_myX;
                                g_walkPrevMyZ = g_myZ;
                                g_walkStuckFrozen = false;
                                g_walkLastProgressCheckTick = now;
                                g_walkApproachTapCooldownUntil = 0;
                                g_walkHeadingValid = false;
                                g_walkSteerState = WalkSteerState::AcquireHeading;
                                g_walkHasSample = false;
                                g_walkPendingCalib = false;
                                g_walkTurnWithW = false;
                                g_walkTurnErrSign = 1.0;
                                g_walkTurnEndTick = 0;
                                if (g_radarInfoLbl) {
                                    if (wrappedThisStep) {
                                        SetWindowTextW(g_radarInfoLbl, lapSummary.c_str());
                                    } else if (g_tourInDetour) {
                                        wchar_t dmsg[128]{};
                                        swprintf_s(dmsg, L"Oto-Tur (Sapma %zu/%zu): Gri pazarlara gidiliyor...",
                                            g_tourDetourIdx + 1, g_tourDynDetours.size());
                                        SetWindowTextW(g_radarInfoLbl, dmsg);
                                    } else {
                                        wchar_t tmsg[128]{};
                                        swprintf_s(tmsg, L"Oto-Tur (%s): Nokta %zu/%zu'e gidiliyor...",
                                            IsTourClosedLoop(g_userTourPoints) ? L"Dongu" : L"Ping-Pong",
                                            g_tourIdx + 1, g_userTourPoints.size());
                                        SetWindowTextW(g_radarInfoLbl, tmsg);
                                    }
                                }
                                UpdateStatusBar();
                            }
                        }
                    }
                }
            } else if (g_scanPhase == ScanPhase::WaitTargetSettle) {
                if (now - g_scanStepTick >= g_scanSettleDelayMs) {
                    const bool movingNow = IsActivelyMovingForScan(now);
                    if (movingNow) {
                        uint16_t deferredSid = g_scanSid;
                        g_scanPhase = ScanPhase::Idle;
                        g_scanSid = 0;
                        if (deferredSid != 0) QueueSellerScanFront(deferredSid);
                    } else {
                        auto mit = g_merchants.find(g_scanSid);
                        if (mit != g_merchants.end() && mit->second.active) {
                            bool isBuy = mit->second.isBuying;
                            char hex[32]{};
                            snprintf(hex, sizeof(hex), "68 %02X %02X %02X",
                                isBuy ? 0x23 : 0x05, g_scanSid & 0xFF, (g_scanSid >> 8) & 0xFF);
                            SendPipeHex(hex);
                            g_scanPhase = ScanPhase::WaitMerchantReply;
                            g_scanStepTick = now;
                        } else {
                            g_scanPhase = ScanPhase::Idle;
                            g_scanSid = 0;
                        }
                    }
                }
            } else if (g_scanPhase == ScanPhase::WaitCloseConfirm) {
                if (g_scanServerOpenOp != 0 && !g_scanCloseRetrySent && (now - g_scanStepTick >= 320ULL)) {
                    SendPipeHex(g_scanCloseOp == 0x27 ? "68 27" : "68 08");
                    g_scanCloseRetrySent = true;
                }
                if (now - g_scanStepTick >= g_scanCloseDelayMs) {
                    g_scanPhase = ScanPhase::Idle;
                    g_scanSid = 0;
                    g_scanCloseOp = 0;
                    g_scanServerOpenOp = 0;
                    g_scanCloseRetrySent = false;
                    g_nextScanReadyTick = now + NextJitterMs(15, 45);
                }
            } else if (g_scanPhase == ScanPhase::WaitMerchantReply) {
                auto mit = g_merchants.find(g_scanSid);
                bool walkedOutOfRange = (g_walking && mit != g_merchants.end() && g_hasMyPos && mit->second.hasPos &&
                    SellerEstDistSq(mit->second) > g_maxScanDistSq && (now - g_scanStepTick >= 350));
                uint64_t replyTimeoutMs = g_walking ? 700ULL : 1000ULL;
                if (walkedOutOfRange || (now - g_scanStepTick >= replyTimeoutMs)) {
                    uint32_t closeDelay = walkedOutOfRange ? NextJitterMs(90, 120) : NextJitterMs(125, 160);
                    if (!walkedOutOfRange && !(g_walking && g_tourPhase == TourPhase::WalkingToWaypoint)) {
                        g_consecTimeouts++;
                        if (g_consecTimeouts >= 2) {
                            uint32_t tShift = static_cast<uint32_t>(std::min(g_consecTimeouts - 2, 4));
                            uint64_t tBackoff = std::min<uint64_t>(2000ULL, 150ULL * (1ULL << tShift)) + NextJitterMs(20, 80);
                            g_scanBackoffUntilTick = now + closeDelay + tBackoff;
                        }
                    }
                    uint16_t timedSid = g_scanSid;
                    if (mit != g_merchants.end()) {
                        SendPipeHex(mit->second.isBuying ? "68 27" : "68 08");
                        g_scanCloseOp = mit->second.isBuying ? 0x27 : 0x08;
                        bool inRange = (!g_hasMyPos ||
                            (mit->second.hasPos && SellerDistSq(mit->second) <= g_maxScanDistSq && SellerEstDistSq(mit->second) <= g_maxScanDistSq));
                        if (!mit->second.triedAltSide && !mit->second.sideConfirmed && mit->second.active && inRange) {
                            mit->second.isBuying = !mit->second.isBuying;
                            mit->second.triedAltSide = true;
                            mit->second.failed = false;
                            QueueSellerScan(timedSid);
                        } else if (!inRange) {
                            if (mit->second.triedAltSide) {
                                mit->second.isBuying = !mit->second.isBuying;
                                mit->second.triedAltSide = false;
                            }
                            mit->second.failed = false;
                            mit->second.busyTemp = false;
                        } else {
                            if (mit->second.triedAltSide) {
                                mit->second.isBuying = !mit->second.isBuying;
                                mit->second.triedAltSide = false;
                            }
                            mit->second.failed = true;
                            mit->second.failX = g_myX;
                            mit->second.failZ = g_myZ;
                            mit->second.hasFailPos = g_hasMyPos;
                            mit->second.busyTemp = false;
                            mit->second.failCount++;
                            mit->second.lastFailTick = now;
                        }
                        g_scanPhase = ScanPhase::WaitCloseConfirm;
                        g_scanCloseRetrySent = false;
                        g_scanCloseDelayMs = closeDelay;
                        g_scanStepTick = now;
                    } else {
                        if (!walkedOutOfRange && g_consecTimeouts >= 2) {
                            uint32_t tShift = static_cast<uint32_t>(std::min(g_consecTimeouts - 2, 4));
                            uint64_t tBackoff = std::min<uint64_t>(2000ULL, 150ULL * (1ULL << tShift)) + NextJitterMs(20, 80);
                            g_scanBackoffUntilTick = now + tBackoff;
                        }
                        g_scanPhase = ScanPhase::Idle;
                        g_scanSid = 0;
                    }
                    UpdateStatusBar();
                }
            }
        } else if (wp == TIMER_JSON) {
            if (g_jsonDirty) {
                uint64_t now = GetTickCount64();
                uint64_t interval = g_walking ? kJsonSaveIntervalWalkMs : kJsonSaveIntervalIdleMs;
                if (g_lastJsonDispatchTick == 0 || (now - g_lastJsonDispatchTick >= interval)) {
                    if (g_jsonInFlightGen != g_jsonDirtyGen) {
                        EnqueuePazarJsonSaveAsync();
                        g_lastJsonDispatchTick = now;
                    }
                }
            }
        } else if (wp == TIMER_UI) {
            if (g_reevalPending) RequestReevaluateNearbyMerchants(true);
            if (g_viewDirty) RebuildActiveTab();
            if (g_statusDirty) FlushStatusBarNow();
            uint64_t nowUi = GetTickCount64();
            static bool s_arbWasGlowing = false;
            static bool s_misWasGlowing = false;
            bool arbGlowing = false;
            for (const auto& r : g_arbRows) {
                if (r.firstSeenTick != 0 && nowUi >= r.firstSeenTick && (nowUi - r.firstSeenTick) < g_newRowGlowMs) {
                    arbGlowing = true;
                    break;
                }
            }
            if (g_activeTab == 2 && g_arbListView && (arbGlowing || s_arbWasGlowing)) {
                InvalidateRect(g_arbListView, nullptr, FALSE);
            }
            s_arbWasGlowing = arbGlowing;

            bool misGlowing = false;
            for (const auto& r : g_misRows) {
                if (r.firstSeenTick != 0 && nowUi >= r.firstSeenTick && (nowUi - r.firstSeenTick) < g_newRowGlowMs) {
                    misGlowing = true;
                    break;
                }
            }
            if (g_activeTab >= 3 && g_misListView && (misGlowing || s_misWasGlowing)) {
                InvalidateRect(g_misListView, nullptr, FALSE);
            }
            s_misWasGlowing = misGlowing;
        } else if (wp == TIMER_WALK) {
            uint64_t now = GetTickCount64();
            AdvanceEstPos(now);
            if (g_walking && (g_tourPhase == TourPhase::WalkingToWaypoint || g_tourPhase == TourPhase::WalkingToOpportunity)) {
                if (!g_pipeConnected.load() || !g_hasMyPos) {
                    StopTour();
                } else {
                    double effX = EffectiveMyX();
                    double effZ = EffectiveMyZ();
                    if (g_tourPhase == TourPhase::WalkingToOpportunity) {
                        auto oit = g_merchants.find(g_walkSid);
                        if (oit == g_merchants.end() || !oit->second.active || !oit->second.hasPos) {
                            StopTour();
                            if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Firsat pazari kapandi!");
                            return 0;
                        }
                        const uint16_t mx = oit->second.posX;
                        const uint16_t mz = oit->second.posZ;
                        const bool merchantMoved = (std::hypot(static_cast<double>(mx) - static_cast<double>(g_oppGoalX),
                                                               static_cast<double>(mz) - static_cast<double>(g_oppGoalZ)) > 15.0);
                        if (merchantMoved || (g_oppGoalX == 0 && g_oppGoalZ == 0)) {
                            g_oppGoalX = mx;
                            g_oppGoalZ = mz;
                        }

                        // ADIM 1-2: Ham g_myX/g_myZ ile gercek merchant mesafesi kontrolu (waypoint'ten ONCE)
                        const double merchantDx = static_cast<double>(g_myX) - static_cast<double>(g_oppGoalX);
                        const double merchantDz = static_cast<double>(g_myZ) - static_cast<double>(g_oppGoalZ);
                        const double merchantDist = std::hypot(merchantDx, merchantDz);
                        if (merchantDist <= 40.0) {
                            const uint16_t arrivedSid = g_walkSid;
                            const uint16_t merchXLog = g_oppGoalX;
                            const uint16_t merchZLog = g_oppGoalZ;
                            g_oppFinalReplanCount = 0;
                            g_oppLastFinalReplanTick = 0;
                            if (g_diagEnabled) {
                                char dline[192]{};
                                snprintf(dline, sizeof(dline),
                                    "%llu OPP_IN_RANGE_OPEN sid=0x%04X dist=%.1f my=(%u,%u) merch=(%u,%u)\n",
                                    static_cast<unsigned long long>(now),
                                    arrivedSid, merchantDist, g_myX, g_myZ, merchXLog, merchZLog);
                                EnqueueDiagLine(dline);
                            }
                            StopTour();
                            if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"FIRSAT ULASILDI! Pazar aciliyor...");
                            if (arrivedSid != 0) {
                                OpenMerchantInGame(arrivedSid);
                            }
                            return 0;
                        }

                        if (now < g_tourSnapBackoffUntilTick) {
                            ReleaseAllWalkKeys();
                            g_walkLastProgressTick = now;
                            return 0;
                        }

                        // ADIM 3 Recovery devam ediyorsa waypoint/final replan atlanir, asagidaki Recovery blogu isletilir.
                        if (g_walkSteerState != WalkSteerState::Recovery) {
                            if (merchantMoved) {
                                uint16_t appX = g_oppGoalX, appZ = g_oppGoalZ;
                                FindMerchantApproachPoint(g_oppGoalX, g_oppGoalZ, g_myX, g_myZ, appX, appZ);
                                PlanWalkPath(g_myX, g_myZ, appX, appZ, "MERCHANT_MOVED");
                                g_oppFinalReplanCount = 0;
                                g_walkBestDist = std::hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                                            static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                            }

                            // ADIM 4: Ara waypoint'ler icin yakinlik + gecis histeresisi (final node'u asla basari saymaz)
                            AdvanceIntermediateWaypoints(effX, effZ, now);

                            // ADIM 5: Final approach waypoint tamamlandi (veya rota bos) ama merchantDist > 40.0
                            const bool onFinalOrEmpty = (g_walkPath.empty() || g_walkPathIdx + 1 >= g_walkPath.size());
                            if (onFinalOrEmpty) {
                                const uint16_t oldAppX = g_walkPath.empty() ? g_walkTargetX : g_walkPath.back().x;
                                const uint16_t oldAppZ = g_walkPath.empty() ? g_walkTargetZ : g_walkPath.back().z;
                                const double finalDistReal = g_walkPath.empty()
                                    ? 0.0
                                    : std::hypot(static_cast<double>(oldAppX) - static_cast<double>(g_myX),
                                                 static_cast<double>(oldAppZ) - static_cast<double>(g_myZ));
                                if (g_walkPath.empty() || finalDistReal <= 10.0) {
                                    if (g_oppLastFinalReplanTick != 0 &&
                                        now >= g_oppLastFinalReplanTick &&
                                        (now - g_oppLastFinalReplanTick) < walkcfg::kOpportunityFinalReplanCooldownMs) {
                                        ReleaseAllWalkKeys();
                                        g_walkLastProgressTick = now;
                                        return 0;
                                    }
                                    if (g_oppFinalReplanCount >= walkcfg::kOpportunityFinalMaxReplans) {
                                        const uint16_t failedSid = g_walkSid;
                                        const uint32_t failCount = g_oppFinalReplanCount;
                                        if (g_diagEnabled) {
                                            char dline[192]{};
                                            snprintf(dline, sizeof(dline),
                                                "%llu OPP_FINAL_FAILED sid=0x%04X dist=%.1f count=%u\n",
                                                static_cast<unsigned long long>(now),
                                                failedSid, merchantDist, failCount);
                                            EnqueueDiagLine(dline);
                                        }
                                        StopTour();
                                        ReleaseAllWalkKeys(true);
                                        if (g_radarInfoLbl) {
                                            wchar_t fmsg[128]{};
                                            swprintf_s(fmsg, L"Saticiya yaklasilamadi: SID 0x%04X", failedSid);
                                            SetWindowTextW(g_radarInfoLbl, fmsg);
                                        }
                                        UpdateStatusBar();
                                        return 0;
                                    }

                                    ReleaseAllWalkKeys(true);
                                    uint16_t newAppX = g_oppGoalX, newAppZ = g_oppGoalZ;
                                    FindMerchantApproachPoint(g_oppGoalX, g_oppGoalZ, g_myX, g_myZ,
                                                              newAppX, newAppZ, oldAppX, oldAppZ, true);
                                    const double sameAsOld = std::hypot(static_cast<double>(newAppX) - static_cast<double>(oldAppX),
                                                                        static_cast<double>(newAppZ) - static_cast<double>(oldAppZ));
                                    const double newAppToMerch = std::hypot(static_cast<double>(newAppX) - static_cast<double>(g_oppGoalX),
                                                                            static_cast<double>(newAppZ) - static_cast<double>(g_oppGoalZ));
                                    if (sameAsOld < 8.0 || newAppToMerch > 30.0) {
                                        newAppX = g_oppGoalX;
                                        newAppZ = g_oppGoalZ;
                                    }
                                    PlanWalkPath(g_myX, g_myZ, newAppX, newAppZ, "OPP_FINAL_REPLAN");
                                    if (g_walkPath.empty()) {
                                        g_walkPath.push_back({ newAppX, newAppZ });
                                        ++g_walkRouteId;
                                        g_walkPathIdx = 0;
                                        g_walkHasPrevReal06 = false;
                                        g_walkPrevReal06RouteId = 0;
                                        g_walkPrevReal06PathIdx = static_cast<size_t>(-1);
                                        g_walkTargetX = newAppX;
                                        g_walkTargetZ = newAppZ;
                                    }
                                    ++g_oppFinalReplanCount;
                                    g_oppLastFinalReplanTick = now;
                                    if (g_diagEnabled) {
                                        char dline[224]{};
                                        snprintf(dline, sizeof(dline),
                                            "%llu OPP_FINAL_REPLAN sid=0x%04X dist=%.1f oldApp=(%u,%u) newApp=(%u,%u) count=%u\n",
                                            static_cast<unsigned long long>(now),
                                            g_walkSid, merchantDist, oldAppX, oldAppZ, newAppX, newAppZ, g_oppFinalReplanCount);
                                        EnqueueDiagLine(dline);
                                    }
                                    g_walkBestDist = std::hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                                                static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                                    g_walkLastProgressTick = now;
                                    g_walkPrevErr = 0.0;
                                    g_walkPrevMyX = g_myX;
                                    g_walkPrevMyZ = g_myZ;
                                    g_walkWait06AfterTurn = false;
                                    g_walkGot06AfterTurn = false;
                                    g_walkPostTurnCooldownUntil = 0;
                                    g_walkSteerState = g_walkHeadingValid ? WalkSteerState::Steering : WalkSteerState::AcquireHeading;
                                    return 0;
                                } else {
                                    g_walkTargetX = oldAppX;
                                    g_walkTargetZ = oldAppZ;
                                }
                            }
                        }
                    } else if (g_tourPhase == TourPhase::WalkingToWaypoint) {
                        if (now < g_tourSnapBackoffUntilTick) {
                            ReleaseAllWalkKeys();
                            g_walkLastProgressTick = now;
                            return 0;
                        }
                        if (g_userTourPoints.empty()) {
                            StopTour();
                            return 0;
                        }
                        if (g_tourIdx >= g_userTourPoints.size()) g_tourIdx = 0;
                        if (g_tourInDetour && g_tourDetourIdx >= g_tourDynDetours.size()) {
                            g_tourInDetour = false;
                            g_tourDynDetours.clear();
                            g_tourDetourIdx = 0;
                        }

                        const Waypoint& curWp = (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size())
                            ? g_tourDynDetours[g_tourDetourIdx] : g_userTourPoints[g_tourIdx];
                        double wdxReal = static_cast<double>(curWp.x) - static_cast<double>(g_myX);
                        double wdzReal = static_cast<double>(curWp.z) - static_cast<double>(g_myZ);
                        double wdistReal = hypot(wdxReal, wdzReal);
                        double wdistEst = hypot(static_cast<double>(curWp.x) - effX, static_cast<double>(curWp.z) - effZ);
                        bool estArrived = (wdistEst <= 18.0 && wdistReal <= 55.0 && g_walkLast06Moving && (now - g_lastPosPacketTick < 1500));
                        if (g_walkCrossedWaypoint && (g_walkCrossedRouteId != g_walkRouteId || wdistReal > 150.0)) {
                            g_walkCrossedWaypoint = false;
                            g_walkCrossedRouteId = 0;
                        }
                        bool needScanCandidate = false;
                        if (wdistReal <= 28.0 || estArrived || g_walkCrossedWaypoint) {
                            if (wdistReal <= 125.0 || g_walkCrossedWaypoint) {
                                for (auto& [msid, mm] : g_merchants) {
                                    if (mm.active && !mm.scanned && !mm.busySkip && !mm.busyTemp &&
                                        SellerDistSq(mm) <= g_maxScanDistSq &&
                                        HasMovedSinceFail(mm) &&
                                        ((mm.failCount < 3 && now >= mm.lastFailTick && (now - mm.lastFailTick >= 5000ULL)) ||
                                         (mm.failCount >= 3 && now >= mm.lastFailTick && (now - mm.lastFailTick >= 60000ULL)))) {
                                        mm.failed = false;
                                        mm.failX = 0;
                                        mm.failZ = 0;
                                        mm.hasFailPos = false;
                                        mm.failCount = 0;
                                    }
                                }
                            }
                            needScanCandidate = (!g_scanQueue.empty() || g_scanPhase != ScanPhase::Idle ||
                                (!g_tourInDetour && g_userTourPoints.size() <= 1) ||
                                HasUnscannedMerchantInStopRange(g_maxScanDistSq, now));
                        }
                        const bool crossedStop = (g_walkCrossedWaypoint && (wdistReal <= 125.0 || (!needScanCandidate && wdistReal <= 160.0)));
                        if (g_walkCrossedWaypoint && !crossedStop && wdistReal > 160.0) {
                            g_walkCrossedWaypoint = false;
                        }

                        if (wdistReal <= 28.0 || estArrived || crossedStop) {
                            g_walkCrossedWaypoint = false;
                            g_consecTimeouts = 0;
                            g_scanBackoffUntilTick = 0;
                            g_nextScanReadyTick = 0;
                            bool needScanHere = needScanCandidate;
                            if (needScanHere) {
                                StopWalking();
                                ReevaluateNearbyMerchants();
                                g_tourPhase = TourPhase::ScanningHere;
                                g_tourPauseMidLeg = false;
                                g_tourSnapCount = 0;
                                g_tourWaitStart = now;
                                g_tourBubbleDoneTick = 0;
                                if (g_radarInfoLbl) {
                                    wchar_t tmsg[128]{};
                                    if (g_tourInDetour) {
                                        swprintf_s(tmsg, L"Oto-Tur (Sapma %zu/%zu): Taraniyor...",
                                            g_tourDetourIdx + 1, g_tourDynDetours.size());
                                    } else {
                                        swprintf_s(tmsg, L"Oto-Tur: Nokta %zu/%zu taraniyor...",
                                            g_tourIdx + 1, g_userTourPoints.size());
                                    }
                                    SetWindowTextW(g_radarInfoLbl, tmsg);
                                }
                                UpdateStatusBar();
                                return 0;
                            }
                            // Nothing to scan at this waypoint -> advance seamlessly without releasing W!
                            bool closedLoop = IsTourClosedLoop(g_userTourPoints);
                            bool wrapped = false;
                            std::wstring lapSummary;
                            if (g_tourInDetour) {
                                ++g_tourDetoursVisitedLap;
                                ++g_tourDetourIdx;
                                if (g_tourDetourIdx >= g_tourDynDetours.size()) {
                                    g_tourInDetour = false;
                                    g_tourDynDetours.clear();
                                    g_tourDetourIdx = 0;
                                    FinishTourLapReset();
                                }
                            } else {
                                size_t nextIdx = NextTourStep(g_tourIdx, g_tourDir, g_userTourPoints.size(), closedLoop, wrapped);
                                if (closedLoop) {
                                    size_t wrapTarget = (g_tourStartIdx < g_userTourPoints.size()) ? g_tourStartIdx : 0;
                                    wrapped = (nextIdx == wrapTarget);
                                }
                                g_tourIdx = nextIdx;
                                if (wrapped) {
                                    std::vector<Waypoint> uncovered = CollectUncoveredTourTargets();
                                    if (!uncovered.empty()) {
                                        BuildDynamicCoverRoute(uncovered,
                                            static_cast<uint16_t>(std::clamp(llround(effX), 0LL, 65535LL)),
                                            static_cast<uint16_t>(std::clamp(llround(effZ), 0LL, 65535LL)),
                                            &g_navMap, kDynCoverRadiusRaw, g_tourDynDetours);
                                        if (!g_tourDynDetours.empty()) {
                                            g_tourInDetour = true;
                                            g_tourDetourIdx = 0;
                                        }
                                    }
                                    CompleteTourLapWrap(now, g_tourDynDetours.size(), lapSummary, g_tourInDetour);
                                }
                            }
                            g_tourSnapCount = 0;
                            if (g_diagEnabled && g_walkSteerState == WalkSteerState::Recovery) {
                                LogDiagRecoveryExit(now, g_walkRouteId, g_walkPathIdx, g_walkRecoverySubPhase, "ilerledi", g_myX, g_myZ);
                            }
                            if (g_walkSteerState == WalkSteerState::Recovery ||
                                g_walkSteerState == WalkSteerState::Turning ||
                                g_walkSteerState == WalkSteerState::PostTurnSettle ||
                                g_keyADown || g_keyDDown || g_keySDown) {
                                SetWalkKey(g_keyADown, 'A', 0x1E, false);
                                SetWalkKey(g_keyDDown, 'D', 0x20, false);
                                SetWalkKey(g_keySDown, 'S', 0x1F, false);
                                SetWalkKey(g_keyWDown, 'W', 0x11, true);
                                g_walkHeadingValid = false;
                                g_walkHasSample = false;
                                g_walkSteerState = WalkSteerState::AcquireHeading;
                                g_walkPendingCalib = false;
                                g_walkTurnEndTick = 0;
                                g_turnUntilTick = 0;
                                g_walkWait06AfterTurn = false;
                                g_walkGot06AfterTurn = false;
                                g_walkPostTurnCooldownUntil = 0;
                                g_walkWStartTick = now;
                            }
                            const Waypoint& nextGoal = (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size())
                                ? g_tourDynDetours[g_tourDetourIdx] : g_userTourPoints[g_tourIdx];
                            PlanWalkPath(static_cast<uint16_t>(std::clamp(llround(effX), 0LL, 65535LL)),
                                         static_cast<uint16_t>(std::clamp(llround(effZ), 0LL, 65535LL)),
                                         nextGoal.x, nextGoal.z, "NEXT_WAYPOINT");
                            g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                                   static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                            g_walkLastProgressTick = now;
                            g_walkTurnsSinceProgress = 0;
                            g_walkStuckFrozen = false;
                            g_walkRecoveryStage = 0;
                            g_walkRecoverySubPhase = 0;
                            g_walkRecoveryUntilTick = 0;
                            g_walkSkipCount = 0;
                            g_walkPrevErr = 0.0;
                            if (g_radarInfoLbl) {
                                if (wrapped) {
                                    SetWindowTextW(g_radarInfoLbl, lapSummary.c_str());
                                } else if (g_tourInDetour) {
                                    wchar_t dmsg[128]{};
                                    swprintf_s(dmsg, L"Oto-Tur (Sapma %zu/%zu): Gri pazarlara gidiliyor...",
                                        g_tourDetourIdx + 1, g_tourDynDetours.size());
                                    SetWindowTextW(g_radarInfoLbl, dmsg);
                                } else {
                                    wchar_t tmsg[128]{};
                                    swprintf_s(tmsg, L"Oto-Tur (%s): Nokta %zu/%zu'e gidiliyor...",
                                        closedLoop ? L"Dongu" : L"Ping-Pong",
                                        g_tourIdx + 1, g_userTourPoints.size());
                                    SetWindowTextW(g_radarInfoLbl, tmsg);
                                }
                            }
                            UpdateStatusBar();
                        } else if (g_walkPathIdx + 1 < g_walkPath.size()) {
                            AdvanceIntermediateWaypoints(effX, effZ, now);
                        } else if (g_walkPath.empty()) {
                            g_walkTargetX = curWp.x;
                            g_walkTargetZ = curWp.z;
                        }
                    }
                    double dx = static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX);
                    double dz = static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ);
                    double dist = sqrt(dx * dx + dz * dz);
                    double estDx = static_cast<double>(g_walkTargetX) - effX;
                    double estDz = static_cast<double>(g_walkTargetZ) - effZ;
                    double estDist = sqrt(estDx * estDx + estDz * estDz);
                    (void)estDx;
                    (void)estDz;
                    (void)estDist;
                    double laX = static_cast<double>(g_walkTargetX);
                    double laZ = static_cast<double>(g_walkTargetZ);
                    bool laPassed = false;
                    double laPassedT = 0.0;
                    double laPassedLat = 0.0;
                    SelectLookaheadPoint(g_walkPath, g_walkPathIdx, effX, effZ,
                                         g_walkTargetX, g_walkTargetZ, laX, laZ,
                                         &laPassed, &laPassedT, &laPassedLat);
                    if (laPassed) {
                        LogDiagPassedNodeOnce(g_walkPathIdx, laPassedT, laPassedLat, now);
                    }
                    double steerDx = laX - static_cast<double>(g_myX);
                    double steerDz = laZ - static_cast<double>(g_myZ);
                    {
                        static uint64_t s_unfocusedSince = 0;
                        static std::wstring s_lastUnfocusedMsg;
                        HWND gw = FindGameWindow();
                        if (!gw || GetForegroundWindow() != gw) {
                            if (s_unfocusedSince == 0) s_unfocusedSince = now;
                            const bool hadWalkKeys = (g_keyWDown || g_keySDown || g_keyADown || g_keyDDown);
                            if (hadWalkKeys) {
                                g_pendingFocusReturnKeyUp = true;
                            }
                            if (g_diagEnabled) {
                                if (g_walkSteerState == WalkSteerState::Recovery) {
                                    LogDiagRecoveryExit(now, g_walkRouteId, g_walkPathIdx, g_walkRecoverySubPhase, "timeout", g_myX, g_myZ);
                                }
                                ResetDiagWallNearTracker();
                            }
                            ReleaseAllWalkKeys(hadWalkKeys);
                            g_walkSteerState = WalkSteerState::AcquireHeading;
                            g_walkHeadingValid = false;
                            g_walkHasSample = false;
                            g_walkPendingCalib = false;
                            g_walkTurnWithW = false;
                            g_walkTurnErrSign = 1.0;
                            g_walkPrevErr = 0.0;
                            g_walkWStartTick = 0;
                            g_walkPulsePauseUntil = 0;
                            g_walkRecoverySubPhase = 0;
                            g_walkLastProgressTick = now;
                            if (g_radarInfoLbl && !g_isTestPipeMode && (now - s_unfocusedSince >= 400)) {
                                wchar_t fmsg[160]{};
                                if (g_tourPhase == TourPhase::WalkingToWaypoint) {
                                    swprintf_s(fmsg, L"Oto-Tur (Nokta %zu/%zu): Oyun penceresi odakta degil - Oyuna tiklayin", g_tourIdx + 1, std::max<size_t>(1, g_userTourPoints.size()));
                                } else {
                                    wcscpy_s(fmsg, L"Firsat Yuruyusu: Oyun penceresi odakta degil - Oyuna tiklayin");
                                }
                                if (s_lastUnfocusedMsg != fmsg) {
                                    s_lastUnfocusedMsg = fmsg;
                                    SetWindowTextW(g_radarInfoLbl, fmsg);
                                }
                            }
                            return 0;
                        }
                        s_unfocusedSince = 0;
                        s_lastUnfocusedMsg.clear();
                        if (g_pendingFocusReturnKeyUp) {
                            g_pendingFocusReturnKeyUp = false;
                            SendScanKey('W', 0x11, false);
                            SendScanKey('S', 0x1F, false);
                            SendScanKey('A', 0x1E, false);
                            SendScanKey('D', 0x20, false);
                        }

                        if (g_walkSteerState == WalkSteerState::Recovery) {
                            g_walkLastProgressTick = now;
                            if (now < g_walkRecoveryUntilTick) {
                                return 0;
                            }
                            // SubPhase 11/21/31: A/D sidestep turn done -> walk forward W to clear obstacle (never S backwards)
                            if (g_walkRecoverySubPhase == 11 || g_walkRecoverySubPhase == 21 || g_walkRecoverySubPhase == 31) {
                                const int prevRecSub = g_walkRecoverySubPhase;
                                SetWalkKey(g_keyADown, 'A', 0x1E, false);
                                SetWalkKey(g_keyDDown, 'D', 0x20, false);
                                SetWalkKey(g_keySDown, 'S', 0x1F, false);
                                SetWalkKey(g_keyWDown, 'W', 0x11, true);
                                uint64_t walkDur = (g_walkRecoverySubPhase == 11) ? 1100ULL :
                                                   (g_walkRecoverySubPhase == 21) ? 1250ULL : 1400ULL;
                                g_walkRecoverySubPhase = 99;
                                g_walkRecoveryUntilTick = now + walkDur;
                                if (g_diagEnabled) {
                                    LogDiagRecoveryStep(now, g_walkRouteId, g_walkPathIdx, g_walkRecoveryStage, prevRecSub, 99, 'W', walkDur, g_myX, g_myZ);
                                }
                                return 0;
                            }
                            const int exitRecSub = g_walkRecoverySubPhase;
                            if (g_diagEnabled) {
                                const double recMoved = std::hypot(static_cast<double>(g_myX) - static_cast<double>(g_diagRecEnterX),
                                                                   static_cast<double>(g_myZ) - static_cast<double>(g_diagRecEnterZ));
                                LogDiagRecoveryExit(now, g_walkRouteId, g_walkPathIdx, exitRecSub, (recMoved >= 15.0) ? "ilerledi" : "replan", g_myX, g_myZ);
                                ResetDiagWallNearTracker();
                            }
                            SetWalkKey(g_keyADown, 'A', 0x1E, false);
                            SetWalkKey(g_keyDDown, 'D', 0x20, false);
                            SetWalkKey(g_keySDown, 'S', 0x1F, false);
                            SetWalkKey(g_keyWDown, 'W', 0x11, true);
                            g_walkRecoverySubPhase = 0;
                            g_walkSteerState = g_walkHeadingValid ? WalkSteerState::Steering : WalkSteerState::AcquireHeading;
                            if (!g_walkHeadingValid) g_walkHasSample = false;
                            g_walkPendingCalib = false;
                            g_walkTurnWithW = false;
                            g_walkTurnErrSign = 1.0;
                            g_walkPrevErr = 0.0;
                            g_walkWStartTick = now;
                            g_walkPulsePauseUntil = 0;
                            g_walkPostTurnCooldownUntil = 0;
                            g_walkWait06AfterTurn = false;
                            g_walkGot06AfterTurn = false;
                            uint16_t recGoalX = (g_tourPhase == TourPhase::WalkingToOpportunity) ? g_oppGoalX
                                : (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size() ? g_tourDynDetours[g_tourDetourIdx].x
                                : (!g_userTourPoints.empty() && g_tourIdx < g_userTourPoints.size() ? g_userTourPoints[g_tourIdx].x : g_walkTargetX));
                            uint16_t recGoalZ = (g_tourPhase == TourPhase::WalkingToOpportunity) ? g_oppGoalZ
                                : (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size() ? g_tourDynDetours[g_tourDetourIdx].z
                                : (!g_userTourPoints.empty() && g_tourIdx < g_userTourPoints.size() ? g_userTourPoints[g_tourIdx].z : g_walkTargetZ));
                            if (g_tourPhase == TourPhase::WalkingToOpportunity) {
                                uint16_t appX = recGoalX, appZ = recGoalZ;
                                FindMerchantApproachPoint(g_oppGoalX, g_oppGoalZ, g_myX, g_myZ, appX, appZ);
                                recGoalX = appX;
                                recGoalZ = appZ;
                            }
                            PlanWalkPath(g_myX, g_myZ, recGoalX, recGoalZ, "RECOVERY_EXIT");
                            g_walkPrevMyX = g_myX;
                            g_walkPrevMyZ = g_myZ;
                            g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                                   static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                            g_walkLastProgressTick = now;
                            return 0;
                        }

                        {
                            const uint64_t walkTimerDtMs = (g_walkLastProgressCheckTick != 0 && now > g_walkLastProgressCheckTick)
                                ? std::min<uint64_t>(250ULL, now - g_walkLastProgressCheckTick) : 0ULL;
                            g_walkLastProgressCheckTick = now;
                            if (dist < g_walkBestDist - 6.0) {
                                if (g_walkRecoveryStage > 0 && dist < g_walkRecoveryStartDist - 30.0) {
                                    g_walkRecoveryStage = 0;
                                }
                                g_walkBestDist = dist;
                                g_walkLastProgressTick = now;
                                g_walkTurnsSinceProgress = 0;
                            }
                            if ((g_walkSteerState == WalkSteerState::Turning ||
                                 g_walkSteerState == WalkSteerState::PostTurnSettle ||
                                 g_walkWait06AfterTurn) &&
                                g_walkTurnsSinceProgress <= 2) {
                                g_walkLastProgressTick += walkTimerDtMs;
                            }
                            if (now >= g_walkLastProgressTick && (now - g_walkLastProgressTick >= 4500)) {
                                if (g_diagEnabled) {
                                    LogDiagStallDetect(now, g_walkRouteId, g_walkPathIdx, g_myX, g_myZ,
                                                       g_walkTargetX, g_walkTargetZ, dist, g_lastPosPacketTick, now - g_walkLastProgressTick);
                                    ResetDiagWallNearTracker();
                                }
                                g_walkLastProgressTick = now;
                                g_walkTurnsSinceProgress = 0;
                                g_walkStuckFrozen = false;
                                g_walkStuckCount++;
                                g_navMap.RecordStuckPoint(g_myX, g_myZ, g_walkPath, g_walkPathIdx, now);
                                uint16_t goalX = (g_tourPhase == TourPhase::WalkingToOpportunity) ? g_oppGoalX
                                    : (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size() ? g_tourDynDetours[g_tourDetourIdx].x
                                    : (!g_userTourPoints.empty() && g_tourIdx < g_userTourPoints.size() ? g_userTourPoints[g_tourIdx].x : g_walkTargetX));
                                uint16_t goalZ = (g_tourPhase == TourPhase::WalkingToOpportunity) ? g_oppGoalZ
                                    : (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size() ? g_tourDynDetours[g_tourDetourIdx].z
                                    : (!g_userTourPoints.empty() && g_tourIdx < g_userTourPoints.size() ? g_userTourPoints[g_tourIdx].z : g_walkTargetZ));
                                if (g_tourPhase == TourPhase::WalkingToOpportunity) {
                                    uint16_t appX = goalX, appZ = goalZ;
                                    FindMerchantApproachPoint(g_oppGoalX, g_oppGoalZ, g_myX, g_myZ, appX, appZ);
                                    goalX = appX;
                                    goalZ = appZ;
                                }
                                PlanWalkPath(g_myX, g_myZ, goalX, goalZ, "STALL_4500");
                                if (g_walkRecoveryStage < 3) {
                                    if (g_walkRecoveryStage == 0) g_walkRecoveryStartDist = dist;
                                    g_walkRecoveryStage++;
                                    if (g_walkRecoveryStage == 2) g_walkStrafeLeft = !g_walkStrafeLeft;
                                    g_walkSteerState = WalkSteerState::Recovery;
                                    ReleaseAllWalkKeys();
                                    g_walkHeadingValid = false;
                                    g_walkHasSample = false;
                                    if (g_walkStrafeLeft) SetWalkKey(g_keyADown, 'A', 0x1E, true);
                                    else SetWalkKey(g_keyDDown, 'D', 0x20, true);
                                    uint64_t turnDur = (g_walkRecoveryStage == 1) ? 900ULL :
                                                       (g_walkRecoveryStage == 2) ? 1000ULL : 1100ULL;
                                    g_walkRecoverySubPhase = (g_walkRecoveryStage == 1) ? 11 :
                                                             (g_walkRecoveryStage == 2) ? 21 : 31;
                                    g_walkRecoveryUntilTick = now + turnDur;
                                    if (g_diagEnabled) {
                                        LogDiagRecoveryEnter(now, g_walkRouteId, g_walkPathIdx, g_walkRecoveryStage,
                                                             g_walkRecoverySubPhase, g_walkStrafeLeft ? 'A' : 'D', turnDur, g_myX, g_myZ);
                                    }
                                    return 0;
                                } else if (g_tourPhase == TourPhase::WalkingToWaypoint) {
                                    if (g_tourInDetour) {
                                        ++g_tourDetourIdx;
                                        if (g_tourDetourIdx < g_tourDynDetours.size()) {
                                            PlanWalkPath(g_myX, g_myZ, g_tourDynDetours[g_tourDetourIdx].x, g_tourDynDetours[g_tourDetourIdx].z, "STALL_DETOUR_NEXT");
                                            if (g_radarInfoLbl) {
                                                wchar_t dmsg[128]{};
                                                swprintf_s(dmsg, L"Oto-Tur (Sapma %zu/%zu): Sonraki gri noktaya geciliyor...",
                                                    g_tourDetourIdx + 1, g_tourDynDetours.size());
                                                SetWindowTextW(g_radarInfoLbl, dmsg);
                                            }
                                        } else {
                                            g_tourInDetour = false;
                                            g_tourDynDetours.clear();
                                            g_tourDetourIdx = 0;
                                            FinishTourLapReset();
                                            PlanWalkPath(g_myX, g_myZ, g_userTourPoints[g_tourIdx].x, g_userTourPoints[g_tourIdx].z, "STALL_DETOUR_END");
                                            if (g_radarInfoLbl) {
                                                wchar_t tmsg[128]{};
                                                swprintf_s(tmsg, L"Oto-Tur (%s): Nokta %zu/%zu'e gidiliyor...",
                                                    IsTourClosedLoop(g_userTourPoints) ? L"Dongu" : L"Ping-Pong",
                                                    g_tourIdx + 1, g_userTourPoints.size());
                                                SetWindowTextW(g_radarInfoLbl, tmsg);
                                            }
                                        }
                                        g_walkHeadingValid = false;
                                        g_walkSteerState = WalkSteerState::AcquireHeading;
                                        g_walkHasSample = false;
                                        g_walkPendingCalib = false;
                                        g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                                               static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                                        g_walkLastProgressTick = now;
                                        g_walkRecoveryStage = 0;
                                        g_walkSkipCount++;
                                        return 0;
                                    }
                                    bool closedLoopRec = IsTourClosedLoop(g_userTourPoints);
                                    if (g_userTourPoints.size() >= 2 && g_walkSkipCount < 4 &&
                                        (dist <= 150.0 || !IsTourTurnaroundEndpoint(g_tourIdx, g_tourDir, g_userTourPoints.size(), closedLoopRec))) {
                                        bool skipWrapped = false;
                                        g_tourIdx = NextTourStep(g_tourIdx, g_tourDir, g_userTourPoints.size(), closedLoopRec, skipWrapped);
                                        if (closedLoopRec) {
                                            size_t wrapTarget = (g_tourStartIdx < g_userTourPoints.size()) ? g_tourStartIdx : 0;
                                            skipWrapped = (g_tourIdx == wrapTarget);
                                        }
                                        if (skipWrapped) {
                                            std::wstring dummySum;
                                            CompleteTourLapWrap(now, 0, dummySum, false);
                                        }
                                        PlanWalkPath(g_myX, g_myZ, g_userTourPoints[g_tourIdx].x, g_userTourPoints[g_tourIdx].z, "STALL_SKIP_WP");
                                        g_walkBestDist = hypot(static_cast<double>(g_walkTargetX) - static_cast<double>(g_myX),
                                                               static_cast<double>(g_walkTargetZ) - static_cast<double>(g_myZ));
                                        g_walkLastProgressTick = now;
                                        g_walkRecoveryStage = 0;
                                        g_walkSkipCount++;
                                        return 0;
                                    }
                                    size_t failedIdx = g_tourIdx + 1;
                                    size_t totalPts = g_userTourPoints.size();
                                    StopTour();
                                    if (g_radarInfoLbl) {
                                        wchar_t smsg[160]{};
                                        swprintf_s(smsg, L"Oto-Tur: Nokta %zu/%zu'e ulasilamadi (engel), tur durduruldu", failedIdx, std::max<size_t>(1, totalPts));
                                        SetWindowTextW(g_radarInfoLbl, smsg);
                                    }
                                    UpdateStatusBar();
                                    return 0;
                                } else {
                                    uint16_t keepNav = g_navSid;
                                    StopTour();
                                    g_navSid = keepNav;
                                    if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"Engel algilandi: Manuel yaklasin");
                                    return 0;
                                }
                            }
                        }

                        // Stop-and-turn in place, then wait for real 06 heading confirmation before any follow-up turn
                        if (g_walkSteerState == WalkSteerState::Turning) {
                            if (now >= g_turnUntilTick) {
                                SetWalkKey(g_keyADown, 'A', 0x1E, false);
                                SetWalkKey(g_keyDDown, 'D', 0x20, false);
                                SetWalkKey(g_keySDown, 'S', 0x1F, false);
                                SetWalkKey(g_keyWDown, 'W', 0x11, true);
                                g_walkTurnEndTick = now;
                                g_walkHasSample = false;
                                g_walkWStartTick = now;
                                g_walkTurnWithW = false;
                                g_walkPrevMyX = g_myX;
                                g_walkPrevMyZ = g_myZ;
                                g_walkStuckFrozen = false;
                                g_walkLastProgressCheckTick = now;
                                g_walkApproachTapCooldownUntil = 0;
                                if (g_walkTurnSignLocked) {
                                    const uint64_t actualTurnMs = (now > g_walkTurnStartTick) ? (now - g_walkTurnStartTick) : 0ULL;
                                    double actualTurnSec = static_cast<double>(actualTurnMs) / 1000.0;
                                    g_walkHeadingAngle = WrapPi(g_walkHeadingAngle + g_walkTurnErrSign * g_walkYawRate * actualTurnSec);
                                    g_walkHeadingValid = true;
                                    if (g_diagEnabled) {
                                        char dline[224]{};
                                        snprintf(dline, sizeof(dline),
                                            "%llu TURN_END routeId=%llu durMs=%llu startHead=%.3f endHead=%.3f meas=ESTIMATED\n",
                                            static_cast<unsigned long long>(now),
                                            static_cast<unsigned long long>(g_walkRouteId),
                                            static_cast<unsigned long long>(actualTurnMs),
                                            g_walkPreTurnHeading, g_walkHeadingAngle);
                                        EnqueueDiagLine(dline);
                                    }
                                    g_walkLast06Moving = true;
                                    g_walkWait06AfterTurn = true;
                                    g_walkGot06AfterTurn = false;
                                    g_walkPostTurnCooldownUntil = now + walkcfg::kPostTurnMaxSettleMs;
                                    g_walkSteerState = WalkSteerState::Steering;
                                } else {
                                    if (g_diagEnabled) {
                                        const uint64_t actualTurnMs = (now > g_walkTurnStartTick) ? (now - g_walkTurnStartTick) : 0ULL;
                                        char dline[224]{};
                                        snprintf(dline, sizeof(dline),
                                            "%llu TURN_END routeId=%llu durMs=%llu startHead=%.3f endHead=%.3f meas=ESTIMATED_UNLOCKED\n",
                                            static_cast<unsigned long long>(now),
                                            static_cast<unsigned long long>(g_walkRouteId),
                                            static_cast<unsigned long long>(actualTurnMs),
                                            g_walkPreTurnHeading, g_walkHeadingAngle);
                                        EnqueueDiagLine(dline);
                                    }
                                    g_walkHeadingValid = false;
                                    g_walkWait06AfterTurn = false;
                                    g_walkGot06AfterTurn = false;
                                    g_walkPostTurnCooldownUntil = 0;
                                    g_walkSteerState = WalkSteerState::AcquireHeading;
                                }
                            }
                        } else if (g_walkSteerState == WalkSteerState::PostTurnSettle) {
                            g_walkHasSample = false;
                            g_walkWStartTick = now;
                            SetWalkKey(g_keyWDown, 'W', 0x11, true);
                            g_walkSteerState = WalkSteerState::AcquireHeading;
                        } else if (g_walkSteerState == WalkSteerState::AcquireHeading) {
                            SetWalkKey(g_keyADown, 'A', 0x1E, false);
                            SetWalkKey(g_keyDDown, 'D', 0x20, false);
                            SetWalkKey(g_keySDown, 'S', 0x1F, false);
                            if (g_walkPulsePauseUntil != 0) {
                                if (now < g_walkPulsePauseUntil) {
                                    SetWalkKey(g_keyWDown, 'W', 0x11, false);
                                } else {
                                    g_walkPulsePauseUntil = 0;
                                    g_walkWStartTick = now;
                                    SetWalkKey(g_keyWDown, 'W', 0x11, true);
                                }
                            } else if (g_walkWStartTick != 0 && (now - g_walkWStartTick >= 1500) &&
                                       (g_lastPosPacketTick < g_walkWStartTick)) {
                                SetWalkKey(g_keyWDown, 'W', 0x11, false);
                                g_walkPulsePauseUntil = now + 60;
                            } else {
                                if (!g_keyWDown) g_walkWStartTick = now;
                                SetWalkKey(g_keyWDown, 'W', 0x11, true);
                            }
                        } else if (g_walkSteerState == WalkSteerState::Steering) {
                            if (g_walkPulsePauseUntil != 0 && now < g_walkPulsePauseUntil) {
                                SetWalkKey(g_keyWDown, 'W', 0x11, false);
                            } else {
                                if (g_walkPulsePauseUntil != 0) {
                                    g_walkPulsePauseUntil = 0;
                                    g_walkWStartTick = now;
                                }
                                if (g_walkWait06AfterTurn) {
                                    const bool minSettleElapsed = (now >= g_walkTurnEndTick + walkcfg::kPostTurnMinSettleMs);
                                    const bool maxSettleElapsed = (now >= g_walkPostTurnCooldownUntil);
                                    // Kalibre oturumda (yaw rate ogrenildi) 06 paketini beklemeden devam et
                                    const bool trustEstimated = g_walkTurnSignLocked && (g_walkCalibCount >= 6);
                                    if (!minSettleElapsed || (!trustEstimated && !g_walkGot06AfterTurn && !maxSettleElapsed)) {
                                        SetWalkKey(g_keyADown, 'A', 0x1E, false);
                                        SetWalkKey(g_keyDDown, 'D', 0x20, false);
                                        SetWalkKey(g_keySDown, 'S', 0x1F, false);
                                        if (!g_keyWDown) g_walkWStartTick = now;
                                        SetWalkKey(g_keyWDown, 'W', 0x11, true);
                                        return 0;
                                    }
                                    if (g_diagEnabled) {
                                        const char* reason = g_walkGot06AfterTurn ? "FRESH_06" : "TIMEOUT";
                                        const uint64_t waitMs = (now >= g_walkTurnEndTick) ? (now - g_walkTurnEndTick) : 0ULL;
                                        const long long age06Ms = (g_lastPosPacketTick > 0 && now >= g_lastPosPacketTick)
                                            ? static_cast<long long>(now - g_lastPosPacketTick) : -1LL;
                                        char dline[192]{};
                                        snprintf(dline, sizeof(dline),
                                            "%llu POST_TURN_EXIT reason=%s waitMs=%llu last06AgeMs=%lld\n",
                                            static_cast<unsigned long long>(now), reason,
                                            static_cast<unsigned long long>(waitMs), age06Ms);
                                        EnqueueDiagLine(dline);
                                    }
                                    if (!g_walkGot06AfterTurn) {
                                        g_walkPrevErr = 0.0;
                                    }
                                    g_walkWait06AfterTurn = false;
                                    g_walkGot06AfterTurn = false;
                                    g_walkPostTurnCooldownUntil = 0;
                                }
                                if (g_diagEnabled) {
                                    if (g_keyWDown) UpdateDiagWallNear(now);
                                    else ResetDiagWallNearTracker();
                                }
                                if (walkcfg::kEnableApproachTap && g_keyWDown && g_walkLast06Moving && g_walkHeadingValid &&
                                    now >= g_walkApproachTapCooldownUntil && (now - g_lastPosPacketTick >= 200ULL)) {
                                    bool needApproachTap = false;
                                    if (g_tourPhase == TourPhase::WalkingToOpportunity) {
                                        const double mDistReal = std::hypot(static_cast<double>(g_oppGoalX) - static_cast<double>(g_myX),
                                                                            static_cast<double>(g_oppGoalZ) - static_cast<double>(g_myZ));
                                        const double mDistEst = std::hypot(static_cast<double>(g_oppGoalX) - effX,
                                                                           static_cast<double>(g_oppGoalZ) - effZ);
                                        if (mDistReal > 40.0 && mDistReal <= 155.0 && mDistEst <= 50.0) {
                                            needApproachTap = true;
                                        }
                                    } else if (g_tourPhase == TourPhase::WalkingToWaypoint && !g_userTourPoints.empty()) {
                                        const Waypoint& curWpTap = (g_tourInDetour && g_tourDetourIdx < g_tourDynDetours.size())
                                            ? g_tourDynDetours[g_tourDetourIdx]
                                            : g_userTourPoints[(g_tourIdx < g_userTourPoints.size()) ? g_tourIdx : 0];
                                        const double wpRealD = std::hypot(static_cast<double>(curWpTap.x) - static_cast<double>(g_myX),
                                                                          static_cast<double>(curWpTap.z) - static_cast<double>(g_myZ));
                                        const double wpEstD = std::hypot(static_cast<double>(curWpTap.x) - effX,
                                                                         static_cast<double>(curWpTap.z) - effZ);
                                        if (wpRealD > 28.0 && wpRealD <= 155.0 && wpEstD <= 38.0) {
                                            const bool closedLoopTap = IsTourClosedLoop(g_userTourPoints);
                                            bool likelyStopOrSharp = (!g_scanQueue.empty() || g_scanPhase != ScanPhase::Idle ||
                                                g_tourInDetour || g_userTourPoints.size() <= 1 ||
                                                IsTourTurnaroundEndpoint(g_tourIdx, g_tourDir, g_userTourPoints.size(), closedLoopTap) ||
                                                HasUnscannedMerchantInStopRange(g_maxScanDistSq, now));
                                            if (!likelyStopOrSharp && g_userTourPoints.size() >= 2) {
                                                const size_t nxtTapIdx = PeekNextTourStep(g_tourIdx, g_tourDir, g_userTourPoints.size(), closedLoopTap);
                                                const double s1x = static_cast<double>(curWpTap.x) - static_cast<double>(g_myX);
                                                const double s1z = static_cast<double>(curWpTap.z) - static_cast<double>(g_myZ);
                                                const double s2x = static_cast<double>(g_userTourPoints[nxtTapIdx].x) - static_cast<double>(curWpTap.x);
                                                const double s2z = static_cast<double>(g_userTourPoints[nxtTapIdx].z) - static_cast<double>(curWpTap.z);
                                                if (std::hypot(s1x, s1z) > 5.0 && std::hypot(s2x, s2z) > 5.0 &&
                                                    std::fabs(WrapPi(atan2(s2x, s2z) - atan2(s1x, s1z))) > 0.55) {
                                                    likelyStopOrSharp = true;
                                                }
                                            }
                                            if (likelyStopOrSharp) needApproachTap = true;
                                        }
                                    }
                                    if (needApproachTap) {
                                        SetWalkKey(g_keyWDown, 'W', 0x11, false);
                                        g_walkPulsePauseUntil = now + 70ULL;
                                        g_walkApproachTapCooldownUntil = now + 350ULL;
                                        return 0;
                                    }
                                }
                                double targetAngle = atan2(steerDx, steerDz);
                                double err = WrapPi(targetAngle - g_walkHeadingAngle);
                                double steerDist = hypot(steerDx, steerDz);
                                bool isFinalNode = (g_walkPathIdx + 1 >= g_walkPath.size());
                                double arriveR = (g_tourPhase == TourPhase::WalkingToOpportunity && isFinalNode)
                                    ? 10.0
                                    : (isFinalNode ? 28.0 : 34.0);
                                double missDist = steerDist * sin(fabs(err));
                                bool onCourseToHit = (steerDist <= arriveR && fabs(err) < 1.20) || (fabs(err) < 0.70 && missDist <= arriveR * 0.85);
                                double errThresh = (steerDist > 120.0) ? 0.28 : (steerDist > 50.0 ? 0.26 : 0.24);
                                if (onCourseToHit || fabs(err) <= errThresh) {
                                    SetWalkKey(g_keyADown, 'A', 0x1E, false);
                                    SetWalkKey(g_keyDDown, 'D', 0x20, false);
                                    SetWalkKey(g_keySDown, 'S', 0x1F, false);
                                    if (!g_keyWDown) g_walkWStartTick = now;
                                    SetWalkKey(g_keyWDown, 'W', 0x11, true);
                                } else {
                                    double signedCmd = err * g_walkTurnSign;
                                    // In KO4FUN, W+A/D held together does not rotate yaw; always release W to turn in place
                                    bool keepW = false;
                                    uint64_t turnMs = 200;
                                    if (g_walkTurnSignLocked) {
                                        double gain = (fabs(err) > 1.2) ? 0.96 : ((fabs(err) > 0.6) ? 0.94 : 0.90);
                                        double msF = (fabs(err) / g_walkYawRate) * 1000.0 * gain;
                                        if ((err * g_walkPrevErr) < 0.0 && fabs(err) < 0.35) msF *= 0.60;
                                        turnMs = static_cast<uint64_t>(std::max(30.0, std::min(2600.0, msF)));
                                    }
                                    g_walkPreTurnHeading = g_walkHeadingAngle;
                                    g_walkTurnStartTick = now;
                                    g_walkPrevErr = err;
                                    g_walkTurnErrSign = (err >= 0.0) ? 1.0 : -1.0;
                                    g_walkPendingCalib = true;
                                    g_walkTurnWithW = keepW;
                                    g_turnUntilTick = now + turnMs;
                                    ++g_walkTurnsSinceProgress;
                                    if (keepW) {
                                        if (!g_keyWDown) g_walkWStartTick = now;
                                        SetWalkKey(g_keyWDown, 'W', 0x11, true);
                                    } else {
                                        SetWalkKey(g_keyWDown, 'W', 0x11, false);
                                        g_walkWStartTick = 0;
                                    }
                                    if (signedCmd > 0.0) {
                                        SetWalkKey(g_keyADown, 'A', 0x1E, false);
                                        SetWalkKey(g_keyDDown, 'D', 0x20, true);
                                    } else {
                                        SetWalkKey(g_keyDDown, 'D', 0x20, false);
                                        SetWalkKey(g_keyADown, 'A', 0x1E, true);
                                    }
                                    if (g_diagEnabled) {
                                        const char turnDirCh = (signedCmd > 0.0) ? 'D' : 'A';
                                        const int curTurnDir = (signedCmd > 0.0) ? 1 : -1;
                                        const long long age06Ms = (g_lastPosPacketTick > 0 && now >= g_lastPosPacketTick)
                                            ? static_cast<long long>(now - g_lastPosPacketTick) : -1LL;
                                        char dline[280]{};
                                        snprintf(dline, sizeof(dline),
                                            "%llu TURN_START idx=%zu routeId=%llu la=(%.1f,%.1f) err=%.3f head=%.3f turnMs=%llu dir=%c last06AgeMs=%lld\n",
                                            static_cast<unsigned long long>(now),
                                            g_walkPathIdx,
                                            static_cast<unsigned long long>(g_walkRouteId),
                                            laX, laZ, err, g_walkHeadingAngle,
                                            static_cast<unsigned long long>(turnMs),
                                            turnDirCh, age06Ms);
                                        EnqueueDiagLine(dline);

                                        const bool sameRouteAndIdx = (g_diagPrevTurnRouteId == g_walkRouteId && g_diagPrevTurnIdx == g_walkPathIdx);
                                        if (g_diagPrevTurnDir != 0 &&
                                            g_diagPrevTurnRouteId == g_walkRouteId &&
                                            curTurnDir != g_diagPrevTurnDir &&
                                            now >= g_diagPrevTurnTick &&
                                            (now - g_diagPrevTurnTick) <= 2500ULL) {
                                            ++g_diagOscReversals;
                                            if (g_diagOscReversals >= 2 &&
                                                (g_diagLastOscLogTick == 0 || (now - g_diagLastOscLogTick) >= 2500ULL)) {
                                                g_diagLastOscLogTick = now;
                                                char oline[224]{};
                                                snprintf(oline, sizeof(oline),
                                                    "%llu TURN_OSCILLATION routeId=%llu idx=%zu reversals=%u dtMs=%llu prevDir=%c curDir=%c err=%.3f\n",
                                                    static_cast<unsigned long long>(now),
                                                    static_cast<unsigned long long>(g_walkRouteId),
                                                    g_walkPathIdx, g_diagOscReversals,
                                                    static_cast<unsigned long long>(now - g_diagPrevTurnTick),
                                                    (g_diagPrevTurnDir > 0) ? 'D' : 'A',
                                                    turnDirCh, err);
                                                EnqueueDiagLine(oline);
                                            }
                                        } else if (g_diagPrevTurnRouteId != g_walkRouteId ||
                                                   (now >= g_diagPrevTurnTick && (now - g_diagPrevTurnTick) > 2500ULL)) {
                                            g_diagOscReversals = 0;
                                        }
                                        if (fabs(err) >= 2.2) {
                                            if (sameRouteAndIdx &&
                                                now >= g_diagPrevTurnTick &&
                                                (now - g_diagPrevTurnTick) <= 6000ULL) {
                                                ++g_diagSpin180Count;
                                            } else {
                                                g_diagSpin180Count = 1;
                                            }
                                            if (g_diagSpin180Count >= 2 &&
                                                (g_diagLastOscLogTick == 0 || (now - g_diagLastOscLogTick) >= 2500ULL)) {
                                                g_diagLastOscLogTick = now;
                                                char oline[256]{};
                                                snprintf(oline, sizeof(oline),
                                                    "%llu TURN_OSCILLATION routeId=%llu idx=%zu reversals=%u dtMs=%llu prevDir=%c curDir=%c err=%.3f mode=SPIN180\n",
                                                    static_cast<unsigned long long>(now),
                                                    static_cast<unsigned long long>(g_walkRouteId),
                                                    g_walkPathIdx, g_diagSpin180Count,
                                                    static_cast<unsigned long long>(now >= g_diagPrevTurnTick ? (now - g_diagPrevTurnTick) : 0ULL),
                                                    (g_diagPrevTurnDir > 0) ? 'D' : ((g_diagPrevTurnDir < 0) ? 'A' : turnDirCh),
                                                    turnDirCh, err);
                                                EnqueueDiagLine(oline);
                                            }
                                        } else if (!sameRouteAndIdx ||
                                                   (now >= g_diagPrevTurnTick && (now - g_diagPrevTurnTick) > 6000ULL)) {
                                            g_diagSpin180Count = 0;
                                        }
                                        g_diagPrevTurnTick = now;
                                        g_diagPrevTurnDir = curTurnDir;
                                        g_diagPrevTurnRouteId = g_walkRouteId;
                                        g_diagPrevTurnIdx = g_walkPathIdx;
                                        ResetDiagWallNearTracker();
                                    }
                                    g_walkSteerState = WalkSteerState::Turning;
                                }
                            }
                        }
                    }
                }
                static uint64_t lastWalkRadarTick = 0;
                if (g_radarHwnd && (now - lastWalkRadarTick >= 150)) {
                    lastWalkRadarTick = now;
                    InvalidateRect(g_radarHwnd, nullptr, FALSE);
                }
            } else if (g_navSid != 0 && g_hasMyPos) {
                // Keep in-game target (22) locked on g_navSid until within 4.0m, and refresh Radar live
                auto nit = g_merchants.find(g_navSid);
                if (nit != g_merchants.end() && nit->second.active && nit->second.hasPos) {
                    double dist = hypot(static_cast<double>(nit->second.posX) - static_cast<double>(g_myX),
                                        static_cast<double>(nit->second.posZ) - static_cast<double>(g_myZ));
                    static uint64_t lastLockTick = 0;
                    if (dist <= 40.0 && g_pipeConnected.load()) {
                        uint16_t arrived = g_navSid;
                        StopWalking();
                        if (g_radarInfoLbl) SetWindowTextW(g_radarInfoLbl, L"HEDEF ULASILDI! Pazar aciliyor...");
                        OpenMerchantInGame(arrived);
                    } else if (now - lastLockTick >= 700 && g_pipeConnected.load() &&
                               g_scanPhase == ScanPhase::Idle && g_scanQueue.empty()) {
                        lastLockTick = now;
                        char tgt[32]{};
                        snprintf(tgt, sizeof(tgt), "22 %02X %02X 01", g_navSid & 0xFF, (g_navSid >> 8) & 0xFF);
                        SendPipeHex(tgt);
                    }
                } else if (nit == g_merchants.end() || !nit->second.active) {
                    StopWalking();
                }
                static uint64_t lastNavRadarTick = 0;
                if (g_radarHwnd && (now - lastNavRadarTick >= 150)) {
                    lastNavRadarTick = now;
                    InvalidateRect(g_radarHwnd, nullptr, FALSE);
                }
            } else if (g_keyWDown || g_keySDown || g_keyADown || g_keyDDown) {
                ReleaseAllWalkKeys();
            }
        }
        return 0;
    case WM_PIPE_EVENT: {
        auto* s = reinterpret_cast<std::string*>(lp);
        if (s) {
            HandlePacketHexEvent(*s);
            delete s;
        }
        return 0;
    }
    case WM_PIPE_STATUS:
        if (wp == 0) {
            if (g_tourPhase != TourPhase::Off) StopTour();
            else if (g_walking) StopWalking();
            g_scanPhase = ScanPhase::Idle;
            g_scanSid = 0;
            g_scanCloseOp = 0;
            g_scanServerOpenOp = 0;
            g_scanCloseRetrySent = false;
            g_userServerOpenOp = 0;
            g_userServerOpenSid = 0;
            g_pendingUserOpenSid = 0;
            g_pendingUserOpenStage = PendingUserOpenStage::None;
            g_pendingUserOpenWaitClose = false;
            g_pendingUserOpenCloseOp = 0;
            g_pendingUserOpenCloseRetrySent = false;
            g_pendingUserOpenStartTick = 0;
            g_userOpenSid = 0;
            g_userOpenInFlightBuy = false;
            g_userOpenRetryCount = 0;
            g_userOpenTriedAlt = false;
            g_userOpenPostStopPending = false;
            g_userOpenSentTick = 0;
        }
        UpdateStatusBar();
        return 0;
    case WM_JSON_SAVED: {
        uint64_t savedGen = static_cast<uint64_t>(lp);
        if (savedGen == g_jsonInFlightGen) {
            g_jsonInFlightGen = 0;
        }
        if (wp == 1 && savedGen == g_jsonDirtyGen) {
            g_jsonDirty = false;
        }
        return 0;
    }
    case WM_DESTROY: {
        g_pipeTargetHwnd.store(nullptr, std::memory_order_release);
        g_hwnd = nullptr;
        StopTour();
        ReleaseAllWalkKeys(true);
        KillTimer(hwnd, TIMER_SCAN);
        KillTimer(hwnd, TIMER_JSON);
        KillTimer(hwnd, TIMER_UI);
        KillTimer(hwnd, TIMER_WALK);
        g_ioStop.store(true, std::memory_order_release);
        if (g_ioWakeEvent) SetEvent(g_ioWakeEvent);
        g_stopPipe.store(true, std::memory_order_release);
        if (g_pipeStopEvent) SetEvent(g_pipeStopEvent);
        bool ioExited = true;
        bool pipeExited = true;
        HANDLE waitThreads[2]{};
        DWORD waitCount = 0;
        if (g_ioThread) waitThreads[waitCount++] = g_ioThread;
        if (g_pipeThread) waitThreads[waitCount++] = g_pipeThread;
        if (waitCount > 0) {
            WaitForMultipleObjects(waitCount, waitThreads, TRUE, 1500);
            if (g_pipeThread && WaitForSingleObject(g_pipeThread, 0) != WAIT_OBJECT_0) {
                CancelSynchronousIo(g_pipeThread);
            }
            WaitForMultipleObjects(waitCount, waitThreads, TRUE, 1500);
        }
        if (g_ioThread) {
            ioExited = (WaitForSingleObject(g_ioThread, 0) == WAIT_OBJECT_0);
            if (ioExited) {
                CloseHandle(g_ioThread);
                g_ioThread = nullptr;
            }
        }
        if (g_pipeThread) {
            pipeExited = (WaitForSingleObject(g_pipeThread, 0) == WAIT_OBJECT_0);
            if (pipeExited) {
                CloseHandle(g_pipeThread);
                g_pipeThread = nullptr;
            }
        }
        if (ioExited && g_ioWakeEvent) {
            CloseHandle(g_ioWakeEvent);
            g_ioWakeEvent = nullptr;
        }
        std::string remHist;
        std::string remDiag;
        AcquireSRWLockExclusive(&g_ioLock);
        remHist.swap(g_ioPendingHistory);
        remDiag.swap(g_ioPendingDiag);
        g_ioHasJsonJob = false;
        g_ioPendingJson.clear();
        ReleaseSRWLockExclusive(&g_ioLock);
        if (!remHist.empty()) AppendHistoryFileChunk(remHist);
        if (!remDiag.empty()) AppendDiagFileChunk(remDiag);
        if (g_jsonDirty) SavePazarJsonAtomic();
        if (pipeExited) {
            if (g_pipeStopEvent) { CloseHandle(g_pipeStopEvent); g_pipeStopEvent = nullptr; }
            if (g_pipeSendEvent) { CloseHandle(g_pipeSendEvent); g_pipeSendEvent = nullptr; }
        }
        MSG drainMsg{};
        while (PeekMessageW(&drainMsg, hwnd, WM_PIPE_EVENT, WM_PIPE_EVENT, PM_REMOVE)) {
            delete reinterpret_cast<std::string*>(drainMsg.lParam);
        }
        if (g_boldFont) {
            DeleteObject(g_boldFont);
            g_boldFont = nullptr;
        }
        if (g_font) {
            DeleteObject(g_font);
            g_font = nullptr;
        }
        SaveYawRateCalib();
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {
    bool noElevate = (lpCmdLine && wcsstr(lpCmdLine, L"--no-elevate") != nullptr);
    if (lpCmdLine) {
        if (const wchar_t* pArg = wcsstr(lpCmdLine, L"--pipe=")) {
            g_isTestPipeMode = true;
            pArg += 7;
            size_t idx = 0;
            while (pArg[idx] && pArg[idx] != L' ' && idx + 1 < ARRAYSIZE(g_pipeName)) {
                g_pipeName[idx] = pArg[idx];
                idx++;
            }
            g_pipeName[idx] = L'\0';
        }
        if (wcsstr(lpCmdLine, L"--fast-target") != nullptr) {
            g_fastTargetMode = true;
        }
        if (wcsstr(lpCmdLine, L"--diag") != nullptr) {
            g_diagEnabled = true;
        }
        if (const wchar_t* gArg = wcsstr(lpCmdLine, L"--glow-ms=")) {
            gArg += 10;
            uint64_t v = wcstoull(gArg, nullptr, 10);
            if (v > 0) g_newRowGlowMs = std::clamp<uint64_t>(v, 150ULL, 600000ULL);
        }
    }
    if (!noElevate && !IsProcessElevated()) {
        wchar_t selfPath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
        wchar_t workDir[MAX_PATH]{};
        wcscpy_s(workDir, selfPath);
        if (wchar_t* slash = wcsrchr(workDir, L'\\')) *(slash + 1) = L'\0';
        HINSTANCE r = ShellExecuteW(nullptr, L"runas", selfPath, (lpCmdLine && lpCmdLine[0]) ? lpCmdLine : L"", workDir, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(r) > 32) {
            return 0;
        }
    }
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES };
    InitCommonControlsEx(&icc);

    GetModuleFileNameW(nullptr, g_exeDir, MAX_PATH);
    if (wchar_t* slash = wcsrchr(g_exeDir, L'\\')) *(slash + 1) = L'\0';
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartupInput gdipInput;
    if (Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr) == Gdiplus::Ok) {
        g_navMap.LoadDefault(g_exeDir);
        Gdiplus::GdiplusShutdown(gdipToken);
        gdipToken = 0;
    }
    swprintf_s(g_jsonPath, L"%spazar_data.json", g_exeDir);
    swprintf_s(g_historyPath, L"%spazar_history.jsonl", g_exeDir);
    swprintf_s(g_diagPath, L"%sscan_diag.log", g_exeDir);
    swprintf_s(g_watchPath, L"%swatchlist.txt", g_exeDir);
    swprintf_s(g_misIgnorePath, L"%smispriced_ignore.txt", g_exeDir);
    swprintf_s(g_tourPointsPath, L"%stour_points.json", g_exeDir);
    LoadHistoryWithBackup(g_historyPath);
    LoadWatchlistFile(g_watchPath);
    LoadMispricedIgnoreFile(g_misIgnorePath);
    LoadSnapshotMeta();
    LoadTourPoints();
    swprintf_s(g_yawRatePath, L"%syawrate.cfg", g_exeDir);
    LoadYawRateCalib();

    wchar_t namesLocal[MAX_PATH]{};
    swprintf_s(namesLocal, L"%sItem_Names.txt", g_exeDir);
    LoadItemNamesFile(namesLocal);
    if (g_itemNames.empty()) {
        swprintf_s(namesLocal, L"%s..\\Item_Names.txt", g_exeDir);
        LoadItemNamesFile(namesLocal);
    }
    if (g_itemNames.empty()) {
        for (const wchar_t* envName : { L"APPDATA", L"LOCALAPPDATA" }) {
            wchar_t envDir[MAX_PATH]{};
            DWORD n = GetEnvironmentVariableW(envName, envDir, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                swprintf_s(namesLocal, L"%s\\Ko4FunPazarSC\\Item_Names.txt", envDir);
                LoadItemNamesFile(namesLocal);
                if (!g_itemNames.empty()) break;
            }
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"Ko4FunPazarSCWnd";
    RegisterClassExW(&wc);

    HANDLE liveMutex = nullptr;
    if (!g_isTestPipeMode) {
        liveMutex = CreateMutexW(nullptr, FALSE, L"Local\\Ko4FunPazarSC_LivePipe");
        if (liveMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            g_multiInstanceDetected = true;
        }
    }

    g_hwnd = CreateWindowExW(0, wc.lpszClassName,
        g_multiInstanceDetected
            ? L"KO4FUN Pazar SC [UYARI: Baska bir PazarSC acik!]"
            : L"KO4FUN Pazar SC - Canli Tarayici, Harita & JSON",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1360, 650,
        nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) {
        if (liveMutex) CloseHandle(liveMutex);
        return 1;
    }
    g_pipeTargetHwnd.store(g_hwnd, std::memory_order_release);

    g_ioWakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (g_ioWakeEvent) {
        g_ioThread = CreateThread(nullptr, 0, DiskIoWorkerThread, nullptr, 0, nullptr);
    }
    g_pipeStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_pipeSendEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_pipeThread = CreateThread(nullptr, 0, PipeClientThread, nullptr, 0, nullptr);

    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_font) { DeleteObject(g_font); g_font = nullptr; }
    if (liveMutex) { CloseHandle(liveMutex); liveMutex = nullptr; }
    if (gdipToken) Gdiplus::GdiplusShutdown(gdipToken);
    return static_cast<int>(msg.wParam);
}
