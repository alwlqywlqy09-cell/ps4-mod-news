#include <SDL2/SDL.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <pthread.h>
#include <sys/select.h>
// Header-free atomic wrapper (avoids OpenOrbis <atomic> -> missing nanosleep error)
template<typename T>
struct NexoraAtomic {
    volatile T val;
    constexpr NexoraAtomic(T init = T{}) : val(init) {}
    inline T load() const { return __atomic_load_n(&val, __ATOMIC_SEQ_CST); }
    inline void store(T v) { __atomic_store_n(&val, v, __ATOMIC_SEQ_CST); }
    inline T exchange(T v) { return __atomic_exchange_n(&val, v, __ATOMIC_SEQ_CST); }
    inline T fetch_add(T v) { return __atomic_fetch_add(&val, v, __ATOMIC_SEQ_CST); }
    inline T fetch_sub(T v) { return __atomic_fetch_sub(&val, v, __ATOMIC_SEQ_CST); }
    inline T operator=(T v) { store(v); return v; }
    inline operator T() const { return load(); }
};
#include <stdarg.h>
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/error.h"
#include "mbedtls/sha256.h"

#ifndef DT_DIR
#define DT_DIR 4
#endif
#ifndef DT_REG
#define DT_REG 8
#endif

#include <orbis/libkernel.h>
#include <orbis/UserService.h>
#include <orbis/Pad.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include <stb/stb_image.h>

extern "C" {
#define pid_t jbc_pid_t
#include "jailbreak.h"
#undef pid_t
}

// Forward declaration: used by the filesystem API before its implementation.
static void copyDirRecursive(const char* srcDir, const char* dstDir, int* outFiles, uint64_t* outBytes, int depth);

static const char* APP_VERSION_STR = "v01.04";
static const int SCREEN_W = 1920;
static const int SCREEN_H = 1080;
static const int MAX_GAMES = 256;
static const int MAX_FAVS = 256;
static const int MAX_PICKER_ITEMS = 256;
static const int MAX_SAVES_LIST = 256;
static const int ICON_SIZE = 512;
static const int PIC_W = 1920;
static const int PIC_H = 1080;
static const size_t MAX_IMAGE_FILE_SIZE = 16 * 1024 * 1024;

static const char* NEXORA_ROOT_DIR = "/data/NEXORA";
static const char* FAV_FILE_PATH = "/data/NEXORA/favorites.txt";
static const char* CONFIG_FILE_PATH = "/data/NEXORA/config.txt";
static const char* CUSTOM_ICONS_DIR = "/data/NEXORA/icons";
static const char* CUSTOM_PICS_DIR = "/data/NEXORA/pics";
static const char* ICON_BACKUP_DIR = "/data/NEXORA/icon_backups";
static const char* SAVE_BACKUP_INTERNAL = "/data/NEXORA/saves";
static const char* NEXORA_PKGS_DIR = "/data/NEXORA/pkgs";
static const char* SAVE_BACKUP_USB = "/mnt/usb0/nexora_saves";

enum AppScreen {
    SCREEN_HOME = 0,
    SCREEN_LIBRARY = 1,
    SCREEN_FAVORITES = 2,
    SCREEN_SYSTEM = 3,
    SCREEN_FILE_PICKER = 4,
    SCREEN_PKG_INSTALLER = 5,
    SCREEN_SAVE_MANAGER = 6
};

enum SortMode { SORT_TITLE_ID = 0, SORT_NAME = 1, SORT_VERSION = 2, SORT_FAV_FIRST = 3 };
enum FilterMode { FILTER_ALL = 0, FILTER_INTERNAL = 1, FILTER_EXTERNAL = 2 };
enum PickerTarget { PICK_ICON = 0, PICK_PIC = 1 };

struct Theme {
    const char* name;
    uint8_t bgR, bgG, bgB;
    uint8_t hdrR, hdrG, hdrB;
    uint8_t cardR, cardG, cardB;
    uint8_t selR, selG, selB;
    uint8_t accR, accG, accB;
    uint8_t brdR, brdG, brdB;
};

static const Theme THEMES[4] = {
    {"CYBER",   10, 16, 28,  15, 24, 42,  18, 30, 52,  26, 48, 82,   0, 220, 255,  45, 85, 130},
    {"OCEAN",    6, 18, 24,  10, 28, 36,  14, 38, 48,  20, 62, 76,  45, 235, 195,  38, 100, 118},
    {"GOLD",    18, 15, 12,  28, 22, 16,  34, 28, 20,  58, 46, 28, 255, 198,  62, 115, 92,  48},
    {"CRIMSON", 20, 10, 14,  32, 14, 20,  38, 18, 26,  68, 28, 40, 255,  78, 108, 120, 52,  68}
};

struct GameEntry {
    char titleId[16];
    char title[128];
    char version[24];
    char source[64];
    bool isExternal;
    bool hasSfo;
    bool hasIcon;
    char iconPath[256];
    char picPath[256];
    uint64_t sizeBytes;
    bool sizeComputed;
    bool isFavorite;
};

struct FileItem {
    char name[128];
    bool isDir;
    uint64_t sizeBytes;
};

struct SaveBackupItem {
    char titleId[16];
    int fileCount;
    uint64_t totalBytes;
};

struct NexoraLncAppParam {
    uint32_t sz;
    uint32_t user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
};

typedef int32_t (*LncInitFn)(void);
typedef int32_t (*LncLaunchFn)(const char* titleId, const char* argv[], NexoraLncAppParam* param);
typedef int32_t (*LoadExecFn)(const char* path, char* const argv[]);
typedef int (*AppInstInitFn)(void);
typedef int (*AppInstPkgFn)(const char* path, void* reserved);
typedef int (*GetCpuTempFn)(int* outTemp);
typedef int (*GetSocTempFn)(int sensorId, int* outTemp);

// Global state
static SDL_Window* g_window = nullptr;
static SDL_Renderer* g_renderer = nullptr;
static OrbisUserServiceUserId g_userId = 0;
static int g_padHandle = -1;
static OrbisPadData g_padState;
static uint32_t g_prevButtons = 0;

static int g_unjailStatus = -999;
static int g_dirsScanned = 0;
static int g_sfoOkCount = 0;
static int g_iconsFoundCount = 0;
static char g_primaryPath[64] = "NONE";

// Config (Theme + Last Played + Fan Threshold)
static int g_themeIdx = 0;
static char g_lastPlayedId[16] = "";
static int g_fanTargetC = 79;          // Safe range 60..80 (79 = PS4 default)
static int g_fanLastRet = -999;        // 0 = applied OK
static bool g_fanSupported = false;
static const int FAN_PRESETS[5] = {60, 65, 70, 75, 79};
static bool g_langAr = false;          // Auto-detected from PS4 system language (21 = Arabic)
static int g_langUserOverride = -1;    // -1 = auto, 0 = EN, 1 = AR

// Thread-safety primitives (keeps SDL2 UI loop 100% non-blocking)
static pthread_mutex_t g_stateMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_toastMutex = PTHREAD_MUTEX_INITIALIZER;

// Embedded Web Control Panel (http://<PS4_IP>:8080)
static const int WEB_PORT = 8080;
static int g_webListenFd = -1;
static NexoraAtomic<bool> g_webRunning(false);
static NexoraAtomic<bool> g_webStopReq(false);
static NexoraAtomic<int> g_webClientCount(0);
static pthread_t g_webThread;
static bool g_webThreadStarted = false;
static char g_ps4IpStr[32] = "0.0.0.0";
static char g_webLastEvent[96] = "READY";
static const char* WEB_UPLOAD_DIR = "/data/NEXORA/uploads";

// Live upload progress state (thread-safe atomics)
static NexoraAtomic<bool> g_uploadActive(false);
static NexoraAtomic<uint64_t> g_uploadBytes(0);
static NexoraAtomic<uint64_t> g_uploadTotal(0);
static char g_uploadName[160] = "";

static void setWebLastEvent(const char* fmt, ...) {
    char tmp[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_stateMutex);
    snprintf(g_webLastEvent, sizeof(g_webLastEvent), "%s", tmp);
    pthread_mutex_unlock(&g_stateMutex);
}

struct NexoraBufGuard {
    uint8_t* ptr;
    explicit NexoraBufGuard(size_t n) : ptr((uint8_t*)malloc(n)) {}
    ~NexoraBufGuard() { if (ptr) free(ptr); }
    NexoraBufGuard(const NexoraBufGuard&) = delete;
    NexoraBufGuard& operator=(const NexoraBufGuard&) = delete;
};

// System info cache
static int g_cpuTempC = -1, g_socTempC = -1;
static uint32_t g_lastSysRefreshMs = 0;
static char g_fwVersion[32] = "UNKNOWN";
static uint64_t g_hddTotalGB = 0, g_hddFreeGB = 0;
static bool g_hddValid = false;
static uint64_t g_usbTotalGB = 0, g_usbFreeGB = 0;
static bool g_usbValid = false;

static GameEntry g_games[MAX_GAMES];
static int g_gameCount = 0;
static char g_favs[MAX_FAVS][16];
static int g_favCount = 0;

static AppScreen g_screen = SCREEN_HOME;
static int g_homeIndex = 0;
static int g_listIndex = 0;
static int g_scrollOffset = 0;
static SortMode g_sortMode = SORT_TITLE_ID;
static FilterMode g_filterMode = FILTER_ALL;

// Image file picker state
static int g_pickerGameIdx = -1;
static PickerTarget g_pickerTarget = PICK_ICON;
static AppScreen g_pickerReturnScreen = SCREEN_LIBRARY;
static char g_pickerDir[512] = "/data";
static FileItem g_pickerItems[MAX_PICKER_ITEMS];
static int g_pickerCount = 0;
static int g_pickerIndex = 0;
static int g_pickerScroll = 0;

// PKG Installer state
static char g_pkgDir[512] = "/mnt/usb0";
static FileItem g_pkgItems[MAX_PICKER_ITEMS];
static int g_pkgCount = 0;
static int g_pkgIndex = 0;
static int g_pkgScroll = 0;

// Save Backups Manager state
static bool g_saveMgrUsb = false;
static SaveBackupItem g_saveItems[MAX_SAVES_LIST];
static int g_saveCount = 0;
static int g_saveIndex = 0;
static int g_saveScroll = 0;

// Image buffer & texture caches
static uint8_t g_imgFileBuf[MAX_IMAGE_FILE_SIZE];
static SDL_Texture* g_iconTex = nullptr;
static char g_iconTexTitleId[16] = "";
static char g_iconStatus[32] = "NO ICON";
static SDL_Texture* g_picTex = nullptr;
static char g_picTexTitleId[16] = "";

// Toast notification (thread-safe: worker threads never call SDL_GetTicks)
static char g_toastText[220] = "";
static uint32_t g_toastExpireMs = 0;
static uint32_t g_toastDurationMs = 4500;
static bool g_toastPending = false;
static bool g_toastIsError = false;
static NexoraAtomic<bool> g_running(true);

// ---------------------------------------------------------------------------
// Minimal 5x7 bitmap font
// ---------------------------------------------------------------------------
struct Glyph { char c; uint8_t rows[7]; };
static const Glyph FONT_5X7[] = {
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}}, {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}}, {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}}, {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}}, {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}}, {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}}, {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}}, {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}}, {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}}, {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}}, {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}}, {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}}, {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}}, {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}}, {'2', {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}}, {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}}, {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}}, {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}}, {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}}, {',', {0x00,0x00,0x00,0x00,0x04,0x04,0x08}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}}, {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'_', {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}}, {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}}, {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
    {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}}, {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'=', {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}}, {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
    {'?', {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}}, {'\'',{0x04,0x04,0x08,0x00,0x00,0x00,0x00}},
    {'&', {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}}, {'*', {0x00,0x15,0x0E,0x1F,0x0E,0x15,0x00}},
    {'#', {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00}}, {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}}, {'%', {0x19,0x1A,0x02,0x04,0x08,0x0B,0x13}},
    {'|', {0x04,0x04,0x04,0x04,0x04,0x04,0x04}}
};

static const uint8_t* findGlyph(char c) {
    char uc = (char)toupper((unsigned char)c);
    size_t count = sizeof(FONT_5X7) / sizeof(FONT_5X7[0]);
    for (size_t i = 0; i < count; i++) {
        if (FONT_5X7[i].c == uc) return FONT_5X7[i].rows;
    }
    return FONT_5X7[0].rows;
}

static void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    if (a < 255) SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_BLEND);
    else SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(g_renderer, r, g, b, a);
    SDL_Rect rc = {x, y, w, h};
    SDL_RenderFillRect(g_renderer, &rc);
    if (a < 255) SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_NONE);
}

static void drawBorder(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    SDL_SetRenderDrawColor(g_renderer, r, g, b, a);
    SDL_Rect rc = {x, y, w, h};
    SDL_RenderDrawRect(g_renderer, &rc);
}

// Crisp 5x7 Pixel Arabic Font (matches native retro pixel style!)
static const uint8_t* findArabicGlyph(uint32_t cp) {
    static const uint8_t G_BLANK[7] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t G_HAMZA[7] = {0x06,0x08,0x0E,0x08,0x00,0x00,0x00};
    static const uint8_t G_ALIF[7]  = {0x04,0x04,0x04,0x04,0x04,0x04,0x00};
    static const uint8_t G_BAA[7]   = {0x00,0x00,0x11,0x11,0x1F,0x00,0x04};
    static const uint8_t G_TAA_M[7] = {0x0A,0x00,0x0E,0x11,0x11,0x0E,0x00};
    static const uint8_t G_TAA[7]   = {0x0A,0x00,0x11,0x11,0x1F,0x00,0x00};
    static const uint8_t G_THAA[7]  = {0x04,0x0A,0x11,0x11,0x1F,0x00,0x00};
    static const uint8_t G_JEEM[7]  = {0x0E,0x02,0x0C,0x10,0x14,0x0E,0x00};
    static const uint8_t G_HAA[7]   = {0x0E,0x02,0x0C,0x10,0x10,0x0E,0x00};
    static const uint8_t G_KHAA[7]  = {0x04,0x0E,0x02,0x0C,0x10,0x0E,0x00};
    static const uint8_t G_DAL[7]   = {0x00,0x06,0x02,0x02,0x0E,0x00,0x00};
    static const uint8_t G_DHAL[7]  = {0x04,0x06,0x02,0x02,0x0E,0x00,0x00};
    static const uint8_t G_RAA[7]   = {0x00,0x00,0x02,0x02,0x04,0x08,0x00};
    static const uint8_t G_ZAA[7]   = {0x04,0x00,0x02,0x02,0x04,0x08,0x00};
    static const uint8_t G_SEEN[7]  = {0x00,0x00,0x15,0x15,0x1F,0x08,0x06};
    static const uint8_t G_SHEEN[7] = {0x04,0x0A,0x15,0x15,0x1F,0x08,0x06};
    static const uint8_t G_SAD[7]   = {0x00,0x06,0x19,0x19,0x1E,0x08,0x06};
    static const uint8_t G_DAD[7]   = {0x04,0x06,0x19,0x19,0x1E,0x08,0x06};
    static const uint8_t G_TAA_E[7] = {0x08,0x08,0x0E,0x09,0x0F,0x00,0x00};
    static const uint8_t G_ZAA_E[7] = {0x0A,0x08,0x0E,0x09,0x0F,0x00,0x00};
    static const uint8_t G_AIN[7]   = {0x00,0x0E,0x08,0x0E,0x10,0x0E,0x00};
    static const uint8_t G_GHAIN[7] = {0x04,0x0E,0x08,0x0E,0x10,0x0E,0x00};
    static const uint8_t G_FAA[7]   = {0x04,0x0E,0x11,0x11,0x1F,0x00,0x00};
    static const uint8_t G_QAF[7]   = {0x0A,0x0E,0x11,0x11,0x0E,0x00,0x00};
    static const uint8_t G_KAF[7]   = {0x02,0x06,0x02,0x12,0x1E,0x00,0x00};
    static const uint8_t G_LAM[7]   = {0x02,0x02,0x02,0x12,0x12,0x0C,0x00};
    static const uint8_t G_MEEM[7]  = {0x00,0x00,0x06,0x09,0x0E,0x08,0x08};
    static const uint8_t G_NOON[7]  = {0x04,0x00,0x11,0x11,0x11,0x0E,0x00};
    static const uint8_t G_HAA_S[7] = {0x00,0x04,0x0A,0x0A,0x04,0x00,0x00};
    static const uint8_t G_WAW[7]   = {0x00,0x06,0x0A,0x0E,0x04,0x08,0x00};
    static const uint8_t G_YAA[7]   = {0x00,0x06,0x08,0x06,0x12,0x0C,0x0A};
    static const uint8_t G_ALIFM[7] = {0x00,0x06,0x08,0x06,0x12,0x0C,0x00};
    switch (cp) {
        case 0x0621: return G_HAMZA;
        case 0x0622: case 0x0623: case 0x0625: case 0x0627: return G_ALIF;
        case 0x0624: return G_WAW;
        case 0x0626: return G_YAA;
        case 0x0628: return G_BAA;
        case 0x0629: return G_TAA_M;
        case 0x062A: return G_TAA;
        case 0x062B: return G_THAA;
        case 0x062C: return G_JEEM;
        case 0x062D: return G_HAA;
        case 0x062E: return G_KHAA;
        case 0x062F: return G_DAL;
        case 0x0630: return G_DHAL;
        case 0x0631: return G_RAA;
        case 0x0632: return G_ZAA;
        case 0x0633: return G_SEEN;
        case 0x0634: return G_SHEEN;
        case 0x0635: return G_SAD;
        case 0x0636: return G_DAD;
        case 0x0637: return G_TAA_E;
        case 0x0638: return G_ZAA_E;
        case 0x0639: return G_AIN;
        case 0x063A: return G_GHAIN;
        case 0x0641: return G_FAA;
        case 0x0642: return G_QAF;
        case 0x0643: return G_KAF;
        case 0x0644: return G_LAM;
        case 0x0645: return G_MEEM;
        case 0x0646: return G_NOON;
        case 0x0647: return G_HAA_S;
        case 0x0648: return G_WAW;
        case 0x0649: return G_ALIFM;
        case 0x064A: return G_YAA;
        default: return G_BLANK;
    }
}

static uint32_t nextUtf8Codepoint(const char** p) {
    const unsigned char* s = (const unsigned char*)(*p);
    if (!*s) return 0;
    if (*s < 0x80) { (*p)++; return *s; }
    if ((*s & 0xE0) == 0xC0 && s[1]) {
        uint32_t cp = ((*s & 0x1F) << 6) | (s[1] & 0x3F);
        (*p) += 2; return cp;
    }
    if ((*s & 0xF0) == 0xE0 && s[1] && s[2]) {
        uint32_t cp = ((*s & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        (*p) += 3; return cp;
    }
    (*p)++; return '?';
}

static void drawGlyphRows(const uint8_t* rows, int x, int y, int scale) {
    for (int row = 0; row < 7; row++) {
        for (int col = 0; col < 5; col++) {
            if (rows[row] & (1 << (4 - col))) {
                SDL_Rect px = {x + col * scale, y + row * scale, scale, scale};
                SDL_RenderFillRect(g_renderer, &px);
            }
        }
    }
}

static void drawText(const char* text, int x, int y, int scale, uint8_t r, uint8_t g, uint8_t b) {
    if (!text) return;
    SDL_SetRenderDrawColor(g_renderer, r, g, b, 255);
    uint32_t cps[192];
    int count = 0;
    bool hasArabic = false;
    const char* p = text;
    while (*p && count < 192) {
        uint32_t cp = nextUtf8Codepoint(&p);
        if (cp == '\n') {
            int cx = x;
            if (hasArabic) {
                for (int i = count - 1; i >= 0; i--) {
                    uint32_t c = cps[i];
                    const uint8_t* rows = (c >= 0x0600 && c <= 0x06FF) ? findArabicGlyph(c) : findGlyph((char)(c < 128 ? c : ' '));
                    drawGlyphRows(rows, cx, y, scale);
                    cx += 6 * scale;
                }
            } else {
                for (int i = 0; i < count; i++) {
                    drawGlyphRows(findGlyph((char)(cps[i] < 128 ? cps[i] : ' ')), cx, y, scale);
                    cx += 6 * scale;
                }
            }
            count = 0; hasArabic = false; y += 9 * scale; continue;
        }
        if (cp >= 0x0600 && cp <= 0x06FF) hasArabic = true;
        cps[count++] = cp;
    }
    int cx = x;
    if (hasArabic) {
        for (int i = count - 1; i >= 0; i--) {
            uint32_t c = cps[i];
            const uint8_t* rows = (c >= 0x0600 && c <= 0x06FF) ? findArabicGlyph(c) : findGlyph((char)(c < 128 ? c : ' '));
            drawGlyphRows(rows, cx, y, scale);
            cx += 6 * scale;
        }
    } else {
        for (int i = 0; i < count; i++) {
            drawGlyphRows(findGlyph((char)(cps[i] < 128 ? cps[i] : ' ')), cx, y, scale);
            cx += 6 * scale;
        }
    }
}

static void drawTextClipped(const char* text, int x, int y, int scale, int maxChars, uint8_t r, uint8_t g, uint8_t b) {
    char buf[160];
    if (maxChars <= 0) return;
    if (maxChars >= (int)sizeof(buf)) maxChars = (int)sizeof(buf) - 1;
    strncpy(buf, text ? text : "", maxChars);
    buf[maxChars] = '\0';
    drawText(buf, x, y, scale, r, g, b);
}

static void setToast(const char* msg, bool isError, uint32_t durationMs = 4500) {
    pthread_mutex_lock(&g_toastMutex);
    snprintf(g_toastText, sizeof(g_toastText), "%s", msg ? msg : "");
    g_toastIsError = isError;
    g_toastDurationMs = durationMs;
    g_toastPending = true;
    pthread_mutex_unlock(&g_toastMutex);
}

static const Theme& T() { return THEMES[g_themeIdx & 3]; }

// ---------------------------------------------------------------------------
// Utility, Config, Jailbreak & CLEAN EXIT
// ---------------------------------------------------------------------------
static int icaseCmp(const char* a, const char* b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++; b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static void sanitizeText(char* dst, size_t dstSize, const char* src) {
    if (!dst || dstSize == 0) return;
    size_t j = 0;
    for (size_t i = 0; src && src[i] != '\0' && j + 1 < dstSize; i++) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '\n' || ch == '\r' || ch == '\t') {
            if (j > 0 && dst[j - 1] != ' ') dst[j++] = ' ';
        } else if (ch >= 32 && ch < 127) {
            dst[j++] = (char)ch;
        }
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = '\0';
}

static void loadConfig() {
    int fd = open(CONFIG_FILE_PATH, O_RDONLY);
    if (fd < 0) return;
    char buf[512];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    char* line = strtok(buf, "\r\n");
    while (line) {
        if (strncmp(line, "THEME=", 6) == 0) {
            int t = atoi(line + 6);
            if (t >= 0 && t < 4) g_themeIdx = t;
        } else if (strncmp(line, "LAST=", 5) == 0) {
            snprintf(g_lastPlayedId, sizeof(g_lastPlayedId), "%s", line + 5);
        } else if (strncmp(line, "FAN=", 4) == 0) {
            int ft = atoi(line + 4);
            if (ft >= 60 && ft <= 80) g_fanTargetC = ft;
        } else if (strncmp(line, "LANG=", 5) == 0) {
            if (strncmp(line + 5, "ar", 2) == 0) { g_langAr = true; g_langUserOverride = 1; }
            else if (strncmp(line + 5, "en", 2) == 0) { g_langAr = false; g_langUserOverride = 0; }
        }
        line = strtok(nullptr, "\r\n");
    }
}

static void saveConfig() {
    char buf[160];
    int len = snprintf(buf, sizeof(buf), "THEME=%d\nLAST=%s\nFAN=%d\nLANG=%s\n", g_themeIdx, g_lastPlayedId, g_fanTargetC, g_langAr ? "ar" : "en");
    int fd = open(CONFIG_FILE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    if (len > 0) write(fd, buf, (size_t)len);
    fsync(fd);
    close(fd);
}

static void clearImageCaches() {
    if (g_iconTex) { SDL_DestroyTexture(g_iconTex); g_iconTex = nullptr; }
    if (g_picTex) { SDL_DestroyTexture(g_picTex); g_picTex = nullptr; }
    g_iconTexTitleId[0] = '\0';
    g_picTexTitleId[0] = '\0';
}

// Official clean exit on PS4 — NEVER return from main()!
static void cleanExitToHome() {
    saveConfig();
    clearImageCaches();
    if (g_padHandle >= 0) { scePadClose(g_padHandle); g_padHandle = -1; }
    int mod = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) mod = sceKernelLoadStartModule("libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod >= 0) {
        void* symExit = nullptr;
        sceKernelDlsym(mod, "sceSystemServiceLoadExec", &symExit);
        if (symExit) ((LoadExecFn)symExit)("exit", nullptr);
    }
    _exit(0);
}

static int doUnjail() {
    struct jbc_cred cr;
    memset(&cr, 0, sizeof(cr));
    if (jbc_get_cred(&cr) != 0) return -1;
    jbc_jailbreak_cred(&cr);
    cr.jdir = 0;
    cr.sceProcType = 0x3800000000000010ULL;
    cr.sonyCred = 0x40001c0000000000ULL;
    cr.sceProcCap = 0x900000000000ff00ULL;
    if (jbc_set_cred(&cr) != 0) return -2;
    return 0;
}

static bool fileReadable(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    uint8_t testByte = 0;
    ssize_t r = read(fd, &testByte, 1);
    close(fd);
    return (r == 1);
}

static bool dirExists(const char* path) {
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

static bool mkdirRecursive(const char* path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return false;
    if (len > 1 && tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (!dirExists(tmp)) {
                if (mkdir(tmp, 0777) != 0 && errno != EEXIST) return false;
            }
            *p = '/';
        }
    }
    if (!dirExists(tmp)) {
        if (mkdir(tmp, 0777) != 0 && errno != EEXIST) return false;
    }
    return true;
}

static bool writeAllBytes(const char* path, const uint8_t* data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return false;
    size_t written = 0;
    while (written < len) {
        ssize_t w = write(fd, data + written, len - written);
        if (w <= 0) { close(fd); return false; }
        written += (size_t)w;
    }
    close(fd);
    return true;
}

static bool copyFileBinary(const char* srcPath, const char* dstPath, uint64_t* outBytes) {
    int inFd = open(srcPath, O_RDONLY);
    if (inFd < 0) return false;
    int outFd = open(dstPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (outFd < 0) { close(inFd); return false; }
    static uint8_t ioBuf[65536];
    bool ok = true;
    uint64_t copied = 0;
    while (true) {
        ssize_t r = read(inFd, ioBuf, sizeof(ioBuf));
        if (r == 0) break;
        if (r < 0) { ok = false; break; }
        ssize_t written = 0;
        while (written < r) {
            ssize_t w = write(outFd, ioBuf + written, (size_t)(r - written));
            if (w <= 0) { ok = false; break; }
            written += w;
        }
        if (!ok) break;
        copied += (uint64_t)r;
    }
    close(outFd);
    close(inFd);
    if (ok && outBytes) *outBytes += copied;
    return ok;
}

static void deleteDirRecursive(const char* path, int depth) {
    if (depth > 8) return;
    DIR* dir = opendir(path);
    if (!dir) { unlink(path); return; }
    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[512];
        snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) deleteDirRecursive(child, depth + 1);
        else unlink(child);
    }
    closedir(dir);
    rmdir(path);
}

static uint64_t getFileSizeLseek(const char* filePath) {
    int fd = open(filePath, O_RDONLY);
    if (fd < 0) return 0;
    off_t sz = lseek(fd, 0, SEEK_END);
    close(fd);
    return (sz > 0) ? (uint64_t)sz : 0;
}

static void measureDirRecursive(const char* path, int* outFiles, uint64_t* outBytes, int depth) {
    if (depth > 8) return;
    DIR* dir = opendir(path);
    if (!dir) return;
    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[512];
        snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        // Avoid musl vs FreeBSD/Orbis struct stat layout mismatch: use d_type / dirExists + lseek(SEEK_END)
        bool isDir = false;
        if (ent->d_type == DT_DIR) {
            isDir = true;
        } else if (ent->d_type == DT_REG) {
            isDir = false;
        } else {
            isDir = dirExists(child);
        }
        if (isDir) {
            measureDirRecursive(child, outFiles, outBytes, depth + 1);
        } else {
            uint64_t fsz = getFileSizeLseek(child);
            if (fsz > 0) {
                if (outFiles) (*outFiles)++;
                if (outBytes) *outBytes += fsz;
            }
        }
    }
    closedir(dir);
}

static bool isImageFileName(const char* name) {
    const char* dot = strrchr(name, '.');
    if (!dot) return false;
    return (icaseCmp(dot, ".png") == 0 || icaseCmp(dot, ".jpg") == 0 ||
            icaseCmp(dot, ".jpeg") == 0 || icaseCmp(dot, ".bmp") == 0);
}

static bool isPkgFileName(const char* name) {
    const char* dot = strrchr(name, '.');
    return (dot && icaseCmp(dot, ".pkg") == 0);
}

static bool isLikelyTitleId(const char* name) {
    if (!name || strlen(name) != 9) return false;
    const char* prefixes[] = {"CUSA", "BREW", "PPSA", "NPXS", "SLUS", "SLES", "SCUS", "SCES"};
    bool okPrefix = false;
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        if (strncmp(name, prefixes[i], 4) == 0) { okPrefix = true; break; }
    }
    if (!okPrefix) return false;
    for (int i = 4; i < 9; i++) {
        if (!isdigit((unsigned char)name[i])) return false;
    }
    return true;
}

static void formatSize(uint64_t bytes, char* out, size_t outSz) {
    if (bytes == 0) snprintf(out, outSz, "UNKNOWN");
    else if (bytes >= 1024ULL * 1024ULL * 1024ULL) snprintf(out, outSz, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024ULL * 1024ULL) snprintf(out, outSz, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else snprintf(out, outSz, "%llu KB", (unsigned long long)((bytes + 1023) / 1024));
}

static uint64_t computeGameSize(GameEntry* ge) {
    if (ge->sizeComputed) return ge->sizeBytes;
    ge->sizeComputed = true;
    uint64_t total = 0;
    const char* gameDirs[] = {
        "/user/app/%s", "/user/patch/%s",
        "/mnt/ext0/user/app/%s", "/mnt/ext0/user/patch/%s",
        "/user/addcont/%s", "/mnt/ext0/user/addcont/%s"
    };
    char path[256];
    for (size_t i = 0; i < sizeof(gameDirs) / sizeof(gameDirs[0]); i++) {
        snprintf(path, sizeof(path), gameDirs[i], ge->titleId);
        if (dirExists(path)) {
            int dummyFiles = 0;
            measureDirRecursive(path, &dummyFiles, &total, 0);
        }
    }
    ge->sizeBytes = total;
    return total;
}

// ---------------------------------------------------------------------------
// Favorites storage (/data/nexora_favorites.txt)
// ---------------------------------------------------------------------------
static void loadFavorites() {
    g_favCount = 0;
    int fd = open(FAV_FILE_PATH, O_RDONLY);
    if (fd < 0) return;
    char buf[8192];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    char* line = strtok(buf, "\r\n");
    while (line && g_favCount < MAX_FAVS) {
        if (strlen(line) >= 4 && strlen(line) < 15) {
            snprintf(g_favs[g_favCount], sizeof(g_favs[g_favCount]), "%s", line);
            g_favCount++;
        }
        line = strtok(nullptr, "\r\n");
    }
}

static void saveFavorites() {
    int fd = open(FAV_FILE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    for (int i = 0; i < g_favCount; i++) { write(fd, g_favs[i], strlen(g_favs[i])); write(fd, "\n", 1); }
    close(fd);
}

static bool isFavoriteId(const char* titleId) {
    for (int i = 0; i < g_favCount; i++) if (strcmp(g_favs[i], titleId) == 0) return true;
    return false;
}

static bool toggleFavoriteId(const char* titleId) {
    for (int i = 0; i < g_favCount; i++) {
        if (strcmp(g_favs[i], titleId) == 0) {
            for (int j = i; j < g_favCount - 1; j++) strcpy(g_favs[j], g_favs[j + 1]);
            g_favCount--; saveFavorites();
            for (int k = 0; k < g_gameCount; k++) if (strcmp(g_games[k].titleId, titleId) == 0) g_games[k].isFavorite = false;
            return false;
        }
    }
    if (g_favCount < MAX_FAVS) {
        snprintf(g_favs[g_favCount], sizeof(g_favs[g_favCount]), "%s", titleId);
        g_favCount++; saveFavorites();
        for (int k = 0; k < g_gameCount; k++) if (strcmp(g_games[k].titleId, titleId) == 0) g_games[k].isFavorite = true;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// PARAM.SFO Parser & System Info
// ---------------------------------------------------------------------------
static uint32_t readU32LE(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t readU16LE(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }

static bool parseParamSfo(const char* path, char* outTitle, size_t titleSz, char* outAppVer, size_t verSz, char* outVer, size_t outVerSz, uint32_t* outSysVer = nullptr) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    static uint8_t buf[65536];
    ssize_t total = 0;
    while (total < (ssize_t)sizeof(buf)) {
        ssize_t n = read(fd, buf + total, sizeof(buf) - total);
        if (n <= 0) break;
        total += n;
    }
    close(fd);
    if (total < 20 || buf[0] != 0x00 || buf[1] != 'P' || buf[2] != 'S' || buf[3] != 'F') return false;

    uint32_t keyTableStart = readU32LE(buf + 8), dataTableStart = readU32LE(buf + 12), entryCount = readU32LE(buf + 16);
    if (keyTableStart >= (uint32_t)total || dataTableStart >= (uint32_t)total) return false;

    bool gotAny = false;
    for (uint32_t i = 0; i < entryCount; i++) {
        uint32_t entryOff = 20 + i * 16;
        if (entryOff + 16 > (uint32_t)total) break;
        uint16_t keyOff = readU16LE(buf + entryOff), dataFmt = readU16LE(buf + entryOff + 2);
        uint32_t dataLen = readU32LE(buf + entryOff + 4), dataOff = readU32LE(buf + entryOff + 12);
        uint32_t kPos = keyTableStart + keyOff, dPos = dataTableStart + dataOff;
        if (kPos >= (uint32_t)total || dPos >= (uint32_t)total) continue;
        if (dPos + dataLen > (uint32_t)total) dataLen = (uint32_t)total - dPos;
        const char* key = (const char*)(buf + kPos);
        if (dataFmt == 0x0404 && outSysVer && strcmp(key, "SYSTEM_VER") == 0 && dataLen >= 4) {
            *outSysVer = readU32LE(buf + dPos); gotAny = true;
        } else if (dataFmt == 0x0204 || dataFmt == 0x0004) {
            char val[256];
            size_t copyLen = dataLen < sizeof(val) - 1 ? dataLen : sizeof(val) - 1;
            memcpy(val, buf + dPos, copyLen); val[copyLen] = '\0';
            if (outTitle && strcmp(key, "TITLE") == 0) { sanitizeText(outTitle, titleSz, val); if (outTitle[0]) gotAny = true; }
            else if (outAppVer && strcmp(key, "APP_VER") == 0) { sanitizeText(outAppVer, verSz, val); if (outAppVer[0]) gotAny = true; }
            else if (outVer && strcmp(key, "VERSION") == 0) { sanitizeText(outVer, outVerSz, val); if (outVer[0]) gotAny = true; }
        }
    }
    return gotAny;
}

struct OrbisStatfs {
    uint32_t f_version;
    uint32_t f_type;
    uint64_t f_flags;
    uint64_t f_bsize;
    uint64_t f_iosize;
    uint64_t f_blocks;
    uint64_t f_bfree;
    int64_t  f_bavail;
    uint8_t  _pad[2288];
};

static bool queryOrbisSpaceGB(const char* path, uint64_t* outTotalGB, uint64_t* outFreeGB) {
    struct OrbisStatfs stfs;
    memset(&stfs, 0, sizeof(stfs));
    // FreeBSD/Orbis SYS_statfs = 396 (direct inline syscall avoids missing header/link symbol in OpenOrbis)
    int64_t ret = -1;
    uint64_t sysNum = 396;
    uint8_t carry = 0;
    asm volatile(
        "syscall\n"
        "setc %1\n"
        : "=a"(ret), "=q"(carry)
        : "0"(sysNum), "D"(path), "S"(&stfs)
        : "rcx", "r11", "memory"
    );
    int rc = carry ? -1 : (int)ret;
    if (rc != 0 || stfs.f_bsize == 0 || stfs.f_blocks == 0) return false;
    uint64_t totalBytes = stfs.f_blocks * stfs.f_bsize;
    uint64_t freeBlocks = (stfs.f_bavail > 0) ? (uint64_t)stfs.f_bavail : stfs.f_bfree;
    uint64_t freeBytes = freeBlocks * stfs.f_bsize;
    uint64_t totalGB = totalBytes / (1024ULL * 1024ULL * 1024ULL);
    uint64_t freeGB = freeBytes / (1024ULL * 1024ULL * 1024ULL);
    if (totalGB == 0 || totalGB > 32768 || freeGB > totalGB) return false;
    *outTotalGB = totalGB;
    *outFreeGB = freeGB;
    return true;
}

static void refreshSystemStats(bool force) {
    uint32_t now = SDL_GetTicks();
    if (!force && (now - g_lastSysRefreshMs) < 3000) return;
    g_lastSysRefreshMs = now;

    g_hddValid = queryOrbisSpaceGB("/user", &g_hddTotalGB, &g_hddFreeGB);
    if (dirExists("/mnt/usb0")) g_usbValid = queryOrbisSpaceGB("/mnt/usb0", &g_usbTotalGB, &g_usbFreeGB);
    else g_usbValid = false;

    if (strcmp(g_fwVersion, "UNKNOWN") == 0) {
        OrbisKernelSwVersion sw;
        memset(&sw, 0, sizeof(sw));
        sw.Size = sizeof(sw);
        if (sceKernelGetSystemSwVersion(&sw) == 0 && sw.VersionString[0] != '\0') {
            sanitizeText(g_fwVersion, sizeof(g_fwVersion), sw.VersionString);
        } else {
            uint32_t sysVer = 0;
            if (parseParamSfo("/system/vsh/app/NPXS20001/sce_sys/param.sfo", nullptr, 0, nullptr, 0, nullptr, 0, &sysVer) && sysVer != 0) {
                snprintf(g_fwVersion, sizeof(g_fwVersion), "%X.%02X", (sysVer >> 24) & 0xFF, (sysVer >> 16) & 0xFF);
            }
        }
    }

    void *symCpu = nullptr, *symSoc = nullptr;
    sceKernelDlsym(0x2001, "sceKernelGetCpuTemperature", &symCpu);
    sceKernelDlsym(0x2001, "sceKernelGetSocSensorTemperature", &symSoc);
    if (symCpu) { int t = -1; if (((GetCpuTempFn)symCpu)(&t) == 0 && t > 0 && t < 150) g_cpuTempC = t; }
    if (symSoc) { int t = -1; if (((GetSocTempFn)symSoc)(0, &t) == 0 && t > 0 && t < 150) g_socTempC = t; }
}

static void findBestIconAndPic(const char* titleId, char* outIcon, size_t iconSz, char* outPic, size_t picSz) {
    char cand[256];
    const char* iconFmts[] = {
        "/data/nexora_icons/%s.png", "/user/appmeta/%s/icon0.png", "/user/appmeta/external/%s/icon0.png",
        "/system_data/priv/appmeta/%s/icon0.png", "/system_data/priv/appmeta/external/%s/icon0.png",
        "/user/app/%s/sce_sys/icon0.png", "/mnt/ext0/user/app/%s/sce_sys/icon0.png",
        "/user/appmeta/%s/icon0_00.png", "/user/appmeta/external/%s/icon0_00.png"
    };
    outIcon[0] = '\0';
    for (size_t i = 0; i < sizeof(iconFmts) / sizeof(iconFmts[0]); i++) {
        snprintf(cand, sizeof(cand), iconFmts[i], titleId);
        if (fileReadable(cand)) { snprintf(outIcon, iconSz, "%s", cand); break; }
    }
    const char* picFmts[] = {
        "/data/nexora_pics/%s.png", "/user/appmeta/%s/pic1.png", "/user/appmeta/external/%s/pic1.png",
        "/system_data/priv/appmeta/%s/pic1.png", "/user/app/%s/sce_sys/pic1.png",
        "/mnt/ext0/user/app/%s/sce_sys/pic1.png", "/user/appmeta/%s/pic0.png", "/user/appmeta/external/%s/pic0.png"
    };
    outPic[0] = '\0';
    for (size_t i = 0; i < sizeof(picFmts) / sizeof(picFmts[0]); i++) {
        snprintf(cand, sizeof(cand), picFmts[i], titleId);
        if (fileReadable(cand)) { snprintf(outPic, picSz, "%s", cand); break; }
    }
}

static int findGameIndex(const char* titleId) {
    for (int i = 0; i < g_gameCount; i++) if (strcmp(g_games[i].titleId, titleId) == 0) return i;
    return -1;
}

static void enrichGameMetadata(GameEntry* ge) {
    char sfoPath[256], titleBuf[128] = "", appVerBuf[24] = "", verBuf[24] = "";
    const char* baseSfoFmts[] = {
        "/system_data/priv/appmeta/%s/param.sfo", "/system_data/priv/appmeta/external/%s/param.sfo",
        "/user/appmeta/%s/param.sfo", "/user/appmeta/external/%s/param.sfo",
        "/user/app/%s/sce_sys/param.sfo", "/mnt/ext0/user/app/%s/sce_sys/param.sfo"
    };
    for (size_t i = 0; i < sizeof(baseSfoFmts) / sizeof(baseSfoFmts[0]); i++) {
        snprintf(sfoPath, sizeof(sfoPath), baseSfoFmts[i], ge->titleId);
        if (parseParamSfo(sfoPath, titleBuf, sizeof(titleBuf), appVerBuf, sizeof(appVerBuf), verBuf, sizeof(verBuf))) {
            ge->hasSfo = true;
            if (titleBuf[0]) snprintf(ge->title, sizeof(ge->title), "%s", titleBuf);
            if (appVerBuf[0]) snprintf(ge->version, sizeof(ge->version), "%s", appVerBuf);
            else if (verBuf[0]) snprintf(ge->version, sizeof(ge->version), "%s", verBuf);
            break;
        }
    }
    const char* patchSfoFmts[] = {
        "/system_data/priv/appmeta/patch/%s/param.sfo", "/user/patch/%s/sce_sys/param.sfo",
        "/mnt/ext0/user/patch/%s/sce_sys/param.sfo", "/system_data/priv/appmeta/external/patch/%s/param.sfo"
    };
    for (size_t i = 0; i < sizeof(patchSfoFmts) / sizeof(patchSfoFmts[0]); i++) {
        char pTitle[128] = "", pAppVer[24] = "", pVer[24] = "";
        snprintf(sfoPath, sizeof(sfoPath), patchSfoFmts[i], ge->titleId);
        if (parseParamSfo(sfoPath, pTitle, sizeof(pTitle), pAppVer, sizeof(pAppVer), pVer, sizeof(pVer))) {
            ge->hasSfo = true;
            if (pAppVer[0]) snprintf(ge->version, sizeof(ge->version), "%s", pAppVer);
            else if (pVer[0]) snprintf(ge->version, sizeof(ge->version), "%s", pVer);
            if (!titleBuf[0] && pTitle[0]) snprintf(ge->title, sizeof(ge->title), "%s", pTitle);
            break;
        }
    }
    findBestIconAndPic(ge->titleId, ge->iconPath, sizeof(ge->iconPath), ge->picPath, sizeof(ge->picPath));
    ge->hasIcon = (ge->iconPath[0] != '\0');
}

static void scanDirectory(const char* rootPath, bool isExt) {
    DIR* dir = opendir(rootPath);
    if (!dir) return;
    if (strcmp(g_primaryPath, "NONE") == 0) snprintf(g_primaryPath, sizeof(g_primaryPath), "%s", rootPath);
    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        if (ent->d_name[0] == '.') continue;
        g_dirsScanned++;
        if (!isLikelyTitleId(ent->d_name) || findGameIndex(ent->d_name) >= 0) continue;
        if (g_gameCount >= MAX_GAMES) break;
        GameEntry* ge = &g_games[g_gameCount++];
        memset(ge, 0, sizeof(GameEntry));
        snprintf(ge->titleId, sizeof(ge->titleId), "%s", ent->d_name);
        snprintf(ge->title, sizeof(ge->title), "%s", ent->d_name);
        snprintf(ge->version, sizeof(ge->version), "01.00");
        snprintf(ge->source, sizeof(ge->source), "%s", rootPath);
        ge->isExternal = isExt;
        ge->isFavorite = isFavoriteId(ge->titleId);
    }
    closedir(dir);
}

static void scanAllGames() {
    clearImageCaches();
    g_gameCount = 0; g_dirsScanned = 0; g_sfoOkCount = 0; g_iconsFoundCount = 0;
    snprintf(g_primaryPath, sizeof(g_primaryPath), "NONE");
    loadFavorites();
    scanDirectory("/user/appmeta", false);
    scanDirectory("/user/appmeta/external", true);
    scanDirectory("/system_data/priv/appmeta", false);
    scanDirectory("/system_data/priv/appmeta/external", true);
    scanDirectory("/user/app", false);
    scanDirectory("/mnt/ext0/user/app", true);
    for (int i = 0; i < g_gameCount; i++) {
        enrichGameMetadata(&g_games[i]);
        if (g_games[i].hasSfo) g_sfoOkCount++;
        if (g_games[i].hasIcon) g_iconsFoundCount++;
    }
    g_listIndex = 0; g_scrollOffset = 0;
}

// ---------------------------------------------------------------------------
// Image loaders
// ---------------------------------------------------------------------------
static SDL_Texture* loadTextureFromPath(const char* path, SDL_BlendMode blend, char* errOut, size_t errSz) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { if (errOut) snprintf(errOut, errSz, "OPEN ERR"); return nullptr; }
    size_t total = 0;
    while (total < MAX_IMAGE_FILE_SIZE) {
        ssize_t n = read(fd, g_imgFileBuf + total, MAX_IMAGE_FILE_SIZE - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    close(fd);
    if (total < 16) { if (errOut) snprintf(errOut, errSz, "EMPTY"); return nullptr; }
    int w = 0, h = 0, comp = 0;
    unsigned char* pixels = stbi_load_from_memory(g_imgFileBuf, (int)total, &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        if (errOut) snprintf(errOut, errSz, "DECODE ERR");
        return nullptr;
    }
    SDL_Texture* tex = nullptr;
    SDL_Surface* surf = SDL_CreateRGBSurfaceFrom(pixels, w, h, 32, w * 4, 0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000);
    if (surf) { tex = SDL_CreateTextureFromSurface(g_renderer, surf); SDL_FreeSurface(surf); }
    if (!tex) {
        tex = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex) SDL_UpdateTexture(tex, nullptr, pixels, w * 4);
    }
    stbi_image_free(pixels);
    if (!tex) { if (errOut) snprintf(errOut, errSz, "TEX ERR"); return nullptr; }
    SDL_SetTextureBlendMode(tex, blend);
    if (errOut) snprintf(errOut, errSz, "OK");
    return tex;
}

static SDL_Texture* getIconTextureForGame(const GameEntry* ge) {
    if (!ge || !ge->hasIcon || !ge->iconPath[0]) { snprintf(g_iconStatus, sizeof(g_iconStatus), "NO FILE"); return nullptr; }
    if (strcmp(g_iconTexTitleId, ge->titleId) == 0 && g_iconTex) return g_iconTex;
    if (g_iconTex) { SDL_DestroyTexture(g_iconTex); g_iconTex = nullptr; }
    snprintf(g_iconTexTitleId, sizeof(g_iconTexTitleId), "%s", ge->titleId);
    g_iconTex = loadTextureFromPath(ge->iconPath, SDL_BLENDMODE_NONE, g_iconStatus, sizeof(g_iconStatus));
    if (!g_iconTex) g_iconTexTitleId[0] = '\0';
    return g_iconTex;
}

static SDL_Texture* getPicTextureForGame(const GameEntry* ge) {
    if (!ge || !ge->picPath[0]) return nullptr;
    if (strcmp(g_picTexTitleId, ge->titleId) == 0 && g_picTex) return g_picTex;
    if (g_picTex) { SDL_DestroyTexture(g_picTex); g_picTex = nullptr; }
    snprintf(g_picTexTitleId, sizeof(g_picTexTitleId), "%s", ge->titleId);
    g_picTex = loadTextureFromPath(ge->picPath, SDL_BLENDMODE_NONE, nullptr, 0);
    if (!g_picTex) g_picTexTitleId[0] = '\0';
    return g_picTex;
}

// ---------------------------------------------------------------------------
// PNG + DXT1 DDS encoders & System Icon / Background Replacers
// ---------------------------------------------------------------------------
static void writeU32BE(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFF); p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);  p[3] = (uint8_t)(v & 0xFF);
}
static void writeU32LE(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);         p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static uint32_t crc32Update(uint32_t crc, const uint8_t* buf, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int k = 0; k < 8; k++) crc = (crc & 1) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
    }
    return ~crc;
}
static uint32_t adler32Calc(const uint8_t* buf, size_t len) {
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < len; i++) { s1 = (s1 + buf[i]) % 65521U; s2 = (s2 + s1) % 65521U; }
    return (s2 << 16) | s1;
}
static bool writePngChunk(int fd, const char type[4], const uint8_t* data, uint32_t len) {
    uint8_t hdr[8]; writeU32BE(hdr, len); memcpy(hdr + 4, type, 4);
    if (write(fd, hdr, 8) != 8) return false;
    size_t written = 0;
    while (written < len) {
        ssize_t w = write(fd, data + written, len - written);
        if (w <= 0) return false;
        written += (size_t)w;
    }
    uint32_t crc = crc32Update(0, (const uint8_t*)type, 4);
    if (len > 0) crc = crc32Update(crc, data, len);
    uint8_t crcBuf[4]; writeU32BE(crcBuf, crc);
    return (write(fd, crcBuf, 4) == 4);
}
static bool saveRgbaAsPng(const char* path, const uint8_t* rgba, int w, int h) {
    // 24-bit RGB PNG (matches official PS4 icon0/pic0/pic1 spec and cuts size by 25%)
    size_t rowBytes = (size_t)w * 3 + 1, rawSize = rowBytes * (size_t)h;
    uint8_t* raw = (uint8_t*)malloc(rawSize);
    if (!raw) return false;
    for (int y = 0; y < h; y++) {
        uint8_t* dstRow = raw + (size_t)y * rowBytes;
        dstRow[0] = 0;
        const uint8_t* srcRow = rgba + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) {
            dstRow[1 + x * 3 + 0] = srcRow[x * 4 + 0];
            dstRow[1 + x * 3 + 1] = srcRow[x * 4 + 1];
            dstRow[1 + x * 3 + 2] = srcRow[x * 4 + 2];
        }
    }
    size_t numBlocks = (rawSize + 65534) / 65535, zlibSize = 2 + numBlocks * 5 + rawSize + 4;
    uint8_t* zbuf = (uint8_t*)malloc(zlibSize);
    if (!zbuf) { free(raw); return false; }
    size_t pos = 0, rem = rawSize, srcPos = 0;
    zbuf[pos++] = 0x78; zbuf[pos++] = 0x01;
    while (rem > 0) {
        uint16_t bLen = (uint16_t)(rem > 65535 ? 65535 : rem);
        zbuf[pos++] = (rem <= 65535) ? 1 : 0;
        zbuf[pos++] = (uint8_t)(bLen & 0xFF); zbuf[pos++] = (uint8_t)((bLen >> 8) & 0xFF);
        uint16_t nLen = (uint16_t)(~bLen);
        zbuf[pos++] = (uint8_t)(nLen & 0xFF); zbuf[pos++] = (uint8_t)((nLen >> 8) & 0xFF);
        memcpy(zbuf + pos, raw + srcPos, bLen);
        pos += bLen; srcPos += bLen; rem -= bLen;
    }
    writeU32BE(zbuf + pos, adler32Calc(raw, rawSize)); pos += 4;
    free(raw);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { free(zbuf); return false; }
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    bool ok = (write(fd, sig, 8) == 8);
    if (ok) { uint8_t ihdr[13]; writeU32BE(ihdr, (uint32_t)w); writeU32BE(ihdr + 4, (uint32_t)h); ihdr[8]=8; ihdr[9]=2; ihdr[10]=ihdr[11]=ihdr[12]=0; ok = writePngChunk(fd, "IHDR", ihdr, 13); }
    if (ok) ok = writePngChunk(fd, "IDAT", zbuf, (uint32_t)pos);
    if (ok) ok = writePngChunk(fd, "IEND", nullptr, 0);
    close(fd); free(zbuf);
    return ok;
}
static uint16_t packRgb565(uint8_t r, uint8_t g, uint8_t b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }
static bool saveRgbaAsDdsDxt1(const char* path, const uint8_t* rgba, int w, int h) {
    int bxCount = w / 4, byCount = h / 4;
    size_t dataSize = (size_t)bxCount * (size_t)byCount * 8, totalSize = 128 + dataSize;
    uint8_t* out = (uint8_t*)calloc(1, totalSize);
    if (!out) return false;
    memcpy(out, "DDS ", 4); writeU32LE(out + 4, 124); writeU32LE(out + 8, 0x00081007U);
    writeU32LE(out + 12, (uint32_t)h); writeU32LE(out + 16, (uint32_t)w); writeU32LE(out + 20, (uint32_t)dataSize);
    writeU32LE(out + 76, 32); writeU32LE(out + 80, 0x4); memcpy(out + 84, "DXT1", 4); writeU32LE(out + 108, 0x1000);
    uint8_t* dst = out + 128;
    for (int by = 0; by < byCount; by++) {
        for (int bx = 0; bx < bxCount; bx++) {
            int minLum = 999999, maxLum = -1; uint8_t minC[3]={0,0,0}, maxC[3]={255,255,255};
            for (int py = 0; py < 4; py++) for (int px = 0; px < 4; px++) {
                const uint8_t* p = rgba + (size_t)((by * 4 + py) * w + (bx * 4 + px)) * 4;
                int lum = p[0] * 299 + p[1] * 587 + p[2] * 114;
                if (lum < minLum) { minLum = lum; minC[0]=p[0]; minC[1]=p[1]; minC[2]=p[2]; }
                if (lum > maxLum) { maxLum = lum; maxC[0]=p[0]; maxC[1]=p[1]; maxC[2]=p[2]; }
            }
            uint16_t c0 = packRgb565(maxC[0], maxC[1], maxC[2]), c1 = packRgb565(minC[0], minC[1], minC[2]);
            if (c0 < c1) { uint16_t t=c0; c0=c1; c1=t; uint8_t tr=maxC[0],tg=maxC[1],tb=maxC[2]; maxC[0]=minC[0];maxC[1]=minC[1];maxC[2]=minC[2]; minC[0]=tr;minC[1]=tg;minC[2]=tb; }
            int pR[4]={maxC[0],minC[0],(2*maxC[0]+minC[0])/3,(maxC[0]+2*minC[0])/3};
            int pG[4]={maxC[1],minC[1],(2*maxC[1]+minC[1])/3,(maxC[1]+2*minC[1])/3};
            int pB[4]={maxC[2],minC[2],(2*maxC[2]+minC[2])/3,(maxC[2]+2*minC[2])/3};
            uint32_t indices = 0;
            for (int py = 0; py < 4; py++) for (int px = 0; px < 4; px++) {
                const uint8_t* p = rgba + (size_t)((by * 4 + py) * w + (bx * 4 + px)) * 4;
                int bestIdx = 0, bestDist = 0x7FFFFFFF;
                for (int k = 0; k < 4; k++) { int dr=(int)p[0]-pR[k], dg=(int)p[1]-pG[k], db=(int)p[2]-pB[k]; int d=dr*dr+dg*dg+db*db; if (d<bestDist){bestDist=d;bestIdx=k;} }
                indices |= ((uint32_t)bestIdx << (2 * (py * 4 + px)));
            }
            dst[0]=(uint8_t)(c0&0xFF); dst[1]=(uint8_t)((c0>>8)&0xFF); dst[2]=(uint8_t)(c1&0xFF); dst[3]=(uint8_t)((c1>>8)&0xFF);
            writeU32LE(dst + 4, indices); dst += 8;
        }
    }
    bool ok = writeAllBytes(path, out, totalSize); free(out); return ok;
}

static bool applyCustomImageToSystem(GameEntry* ge, const char* srcImagePath, PickerTarget target) {
    if (!ge || !srcImagePath) return false;
    int fd = open(srcImagePath, O_RDONLY);
    if (fd < 0) { setToast("ERROR: CANNOT OPEN IMAGE", true, 5000); return false; }
    size_t total = 0;
    while (total < MAX_IMAGE_FILE_SIZE) {
        ssize_t n = read(fd, g_imgFileBuf + total, MAX_IMAGE_FILE_SIZE - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    close(fd);
    if (total < 16) { setToast("ERROR: IMAGE TOO SMALL", true, 5000); return false; }

    int sw = 0, sh = 0, comp = 0;
    unsigned char* srcPixels = stbi_load_from_memory(g_imgFileBuf, (int)total, &sw, &sh, &comp, 4);
    if (!srcPixels || sw <= 0 || sh <= 0) {
        if (srcPixels) stbi_image_free(srcPixels);
        setToast("ERROR: UNSUPPORTED IMAGE", true, 5000); return false;
    }

    int dw = (target == PICK_ICON) ? ICON_SIZE : PIC_W;
    int dh = (target == PICK_ICON) ? ICON_SIZE : PIC_H;
    uint8_t* dstRgba = (uint8_t*)malloc((size_t)dw * dh * 4);
    if (!dstRgba) { stbi_image_free(srcPixels); setToast("ERROR: OUT OF MEMORY", true, 5000); return false; }
    for (int y = 0; y < dh; y++) {
        int sy = (y * sh) / dh;
        for (int x = 0; x < dw; x++) {
            int sx = (x * sw) / dw;
            memcpy(dstRgba + (size_t)(y * dw + x) * 4, srcPixels + (size_t)(sy * sw + sx) * 4, 4);
        }
    }
    stbi_image_free(srcPixels);

    char backupDir[256];
    snprintf(backupDir, sizeof(backupDir), "%s/%s", ICON_BACKUP_DIR, ge->titleId);
    mkdirRecursive(backupDir);

    const char* targetDirs[] = {
        "/user/appmeta/%s", "/user/appmeta/external/%s",
        "/system_data/priv/appmeta/%s", "/system_data/priv/appmeta/external/%s"
    };
    int replacedCount = 0;

    if (target == PICK_ICON) {
        char bkpPng[320], bkpDds[320], origPng[256], origDds[256], customPng[256];
        snprintf(bkpPng, sizeof(bkpPng), "%s/icon0.png", backupDir);
        snprintf(bkpDds, sizeof(bkpDds), "%s/icon0.dds", backupDir);
        snprintf(origPng, sizeof(origPng), "/user/appmeta/%s/icon0.png", ge->titleId);
        snprintf(origDds, sizeof(origDds), "/user/appmeta/%s/icon0.dds", ge->titleId);
        if (!fileReadable(bkpPng) && fileReadable(origPng)) copyFileBinary(origPng, bkpPng, nullptr);
        if (!fileReadable(bkpDds) && fileReadable(origDds)) copyFileBinary(origDds, bkpDds, nullptr);

        mkdirRecursive(CUSTOM_ICONS_DIR);
        snprintf(customPng, sizeof(customPng), "%s/%s.png", CUSTOM_ICONS_DIR, ge->titleId);
        bool savedLocal = saveRgbaAsPng(customPng, dstRgba, dw, dh);
        for (size_t i = 0; i < sizeof(targetDirs) / sizeof(targetDirs[0]); i++) {
            char dPath[256], tPng[320], tDds[320];
            snprintf(dPath, sizeof(dPath), targetDirs[i], ge->titleId);
            if (!dirExists(dPath)) continue;
            snprintf(tPng, sizeof(tPng), "%s/icon0.png", dPath);
            snprintf(tDds, sizeof(tDds), "%s/icon0.dds", dPath);
            if (saveRgbaAsPng(tPng, dstRgba, dw, dh) | saveRgbaAsDdsDxt1(tDds, dstRgba, dw, dh)) replacedCount++;
        }
        free(dstRgba);
        if (savedLocal || replacedCount > 0) {
            snprintf(ge->iconPath, sizeof(ge->iconPath), "%s", savedLocal ? customPng : origPng);
            ge->hasIcon = true; clearImageCaches();
            char msg[180]; snprintf(msg, sizeof(msg), "ICON REPLACED (%d PATHS) - REBOOT PS4", replacedCount);
            setToast(msg, false, 6000); return true;
        }
    } else {
        char bkpPic1[320], bkpPic0[320], bkpDds1[320], bkpDds0[320], origPic1[256], origPic0[256], origDds1[256], origDds0[256], customPic[256];
        snprintf(bkpPic1, sizeof(bkpPic1), "%s/pic1.png", backupDir);
        snprintf(bkpPic0, sizeof(bkpPic0), "%s/pic0.png", backupDir);
        snprintf(bkpDds1, sizeof(bkpDds1), "%s/pic1.dds", backupDir);
        snprintf(bkpDds0, sizeof(bkpDds0), "%s/pic0.dds", backupDir);
        snprintf(origPic1, sizeof(origPic1), "/user/appmeta/%s/pic1.png", ge->titleId);
        snprintf(origPic0, sizeof(origPic0), "/user/appmeta/%s/pic0.png", ge->titleId);
        snprintf(origDds1, sizeof(origDds1), "/user/appmeta/%s/pic1.dds", ge->titleId);
        snprintf(origDds0, sizeof(origDds0), "/user/appmeta/%s/pic0.dds", ge->titleId);
        if (!fileReadable(bkpPic1) && fileReadable(origPic1)) copyFileBinary(origPic1, bkpPic1, nullptr);
        if (!fileReadable(bkpPic0) && fileReadable(origPic0)) copyFileBinary(origPic0, bkpPic0, nullptr);
        if (!fileReadable(bkpDds1) && fileReadable(origDds1)) copyFileBinary(origDds1, bkpDds1, nullptr);
        if (!fileReadable(bkpDds0) && fileReadable(origDds0)) copyFileBinary(origDds0, bkpDds0, nullptr);

        mkdirRecursive(CUSTOM_PICS_DIR);
        snprintf(customPic, sizeof(customPic), "%s/%s.png", CUSTOM_PICS_DIR, ge->titleId);
        bool savedLocal = saveRgbaAsPng(customPic, dstRgba, dw, dh);
        for (size_t i = 0; i < sizeof(targetDirs) / sizeof(targetDirs[0]); i++) {
            char dPath[256], tPic1[320], tPic0[320], tDds1[320], tDds0[320];
            snprintf(dPath, sizeof(dPath), targetDirs[i], ge->titleId);
            if (!dirExists(dPath)) continue;
            snprintf(tPic1, sizeof(tPic1), "%s/pic1.png", dPath);
            snprintf(tPic0, sizeof(tPic0), "%s/pic0.png", dPath);
            snprintf(tDds1, sizeof(tDds1), "%s/pic1.dds", dPath);
            snprintf(tDds0, sizeof(tDds0), "%s/pic0.dds", dPath);
            bool ok = false;
            ok |= saveRgbaAsPng(tPic1, dstRgba, dw, dh);
            ok |= saveRgbaAsPng(tPic0, dstRgba, dw, dh);
            ok |= saveRgbaAsDdsDxt1(tDds1, dstRgba, dw, dh);
            ok |= saveRgbaAsDdsDxt1(tDds0, dstRgba, dw, dh);
            if (ok) replacedCount++;
        }
        free(dstRgba);
        if (savedLocal || replacedCount > 0) {
            snprintf(ge->picPath, sizeof(ge->picPath), "%s", savedLocal ? customPic : origPic1);
            clearImageCaches();
            char msg[180]; snprintf(msg, sizeof(msg), "PIC0+PIC1 PNG/DDS REPLACED (%d PATHS) - REBOOT PS4", replacedCount);
            setToast(msg, false, 6000); return true;
        }
    }
    setToast("ERROR: FAILED TO WRITE IMAGE", true, 5000);
    return false;
}

static void restoreOriginalIconAndPic(GameEntry* ge) {
    if (!ge) return;
    char bkpPng[320], bkpDds[320], bkpPic1[320], bkpPic0[320], customPng[256], customPic[256];
    snprintf(bkpPng, sizeof(bkpPng), "%s/%s/icon0.png", ICON_BACKUP_DIR, ge->titleId);
    snprintf(bkpDds, sizeof(bkpDds), "%s/%s/icon0.dds", ICON_BACKUP_DIR, ge->titleId);
    snprintf(bkpPic1, sizeof(bkpPic1), "%s/%s/pic1.png", ICON_BACKUP_DIR, ge->titleId);
    snprintf(bkpPic0, sizeof(bkpPic0), "%s/%s/pic0.png", ICON_BACKUP_DIR, ge->titleId);
    snprintf(customPng, sizeof(customPng), "%s/%s.png", CUSTOM_ICONS_DIR, ge->titleId);
    snprintf(customPic, sizeof(customPic), "%s/%s.png", CUSTOM_PICS_DIR, ge->titleId);

    bool hPng = fileReadable(bkpPng), hDds = fileReadable(bkpDds), hPic1 = fileReadable(bkpPic1), hPic0 = fileReadable(bkpPic0);
    if (!hPng && !hDds && !hPic1 && !hPic0) { setToast("NO ORIGINAL BACKUP FOUND", true, 4500); return; }

    const char* targetDirs[] = {
        "/user/appmeta/%s", "/user/appmeta/external/%s",
        "/system_data/priv/appmeta/%s", "/system_data/priv/appmeta/external/%s"
    };
    int restored = 0;
    for (size_t i = 0; i < sizeof(targetDirs) / sizeof(targetDirs[0]); i++) {
        char dPath[256], tPng[320], tDds[320], tPic1[320], tPic0[320];
        snprintf(dPath, sizeof(dPath), targetDirs[i], ge->titleId);
        if (!dirExists(dPath)) continue;
        snprintf(tPng, sizeof(tPng), "%s/icon0.png", dPath);
        snprintf(tDds, sizeof(tDds), "%s/icon0.dds", dPath);
        snprintf(tPic1, sizeof(tPic1), "%s/pic1.png", dPath);
        snprintf(tPic0, sizeof(tPic0), "%s/pic0.png", dPath);
        bool ok = false;
        if (hPng) ok |= copyFileBinary(bkpPng, tPng, nullptr);
        if (hDds) ok |= copyFileBinary(bkpDds, tDds, nullptr);
        if (hPic1) ok |= copyFileBinary(bkpPic1, tPic1, nullptr);
        if (hPic0) ok |= copyFileBinary(bkpPic0, tPic0, nullptr);
        if (ok) restored++;
    }
    unlink(customPng); unlink(customPic);
    findBestIconAndPic(ge->titleId, ge->iconPath, sizeof(ge->iconPath), ge->picPath, sizeof(ge->picPath));
    ge->hasIcon = (ge->iconPath[0] != '\0');
    clearImageCaches();
    char msg[180]; snprintf(msg, sizeof(msg), "ORIGINALS RESTORED (%d PATHS) - REBOOT PS4", restored);
    setToast(msg, false, 5500);
}

// ---------------------------------------------------------------------------
// File Picker, PKG Installer & Save Backups Manager
// ---------------------------------------------------------------------------
static int compareFileItems(const void* a, const void* b) {
    const FileItem* fa = (const FileItem*)a;
    const FileItem* fb = (const FileItem*)b;
    if (strcmp(fa->name, "..") == 0) return -1;
    if (strcmp(fb->name, "..") == 0) return 1;
    if (fa->isDir != fb->isDir) return fa->isDir ? -1 : 1;
    return icaseCmp(fa->name, fb->name);
}

static void loadDirFiltered(const char* path, bool pkgOnly, char* outDir, FileItem* items, int* outCount, int* outIdx, int* outScroll) {
    *outCount = 0; *outIdx = 0; *outScroll = 0;
    snprintf(outDir, 512, "%s", path);
    if (strcmp(path, "/") != 0) {
        snprintf(items[*outCount].name, sizeof(items[0].name), "..");
        items[*outCount].isDir = true; items[*outCount].sizeBytes = 0; (*outCount)++;
    }
    DIR* dir = opendir(path);
    if (!dir) return;
    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr && *outCount < MAX_PICKER_ITEMS) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char full[640];
        if (strcmp(path, "/") == 0) snprintf(full, sizeof(full), "/%s", ent->d_name);
        else snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            snprintf(items[*outCount].name, sizeof(items[0].name), "%s", ent->d_name);
            items[*outCount].isDir = true; items[*outCount].sizeBytes = 0; (*outCount)++;
        } else if (S_ISREG(st.st_mode) && (pkgOnly ? isPkgFileName(ent->d_name) : isImageFileName(ent->d_name))) {
            snprintf(items[*outCount].name, sizeof(items[0].name), "%s", ent->d_name);
            items[*outCount].isDir = false; items[*outCount].sizeBytes = (uint64_t)st.st_size; (*outCount)++;
        }
    }
    closedir(dir);
    if (*outCount > 1) qsort(items, *outCount, sizeof(FileItem), compareFileItems);
}

static void openFilePickerForGame(int gameIdx, PickerTarget target, AppScreen returnScreen) {
    g_pickerGameIdx = gameIdx; g_pickerTarget = target; g_pickerReturnScreen = returnScreen;
    g_screen = SCREEN_FILE_PICKER;
    loadDirFiltered(dirExists("/mnt/usb0") ? "/mnt/usb0" : "/data", false, g_pickerDir, g_pickerItems, &g_pickerCount, &g_pickerIndex, &g_pickerScroll);
}


// ---------------------------------------------------------------------------
// REAL Fan Threshold Control (/dev/icc_fan, ioctl 0xC01C8F07)
// Verified safe range: 60..80 C (79 C = PS4 Pro/default threshold)
// ---------------------------------------------------------------------------
static inline int orbisIoctl(int fd, unsigned long req, void* arg) {
    int64_t ret = -1;
    uint64_t sysNum = 54; // FreeBSD/Orbis SYS_ioctl
    uint8_t carry = 0;
    asm volatile(
        "syscall\n"
        "setc %1\n"
        : "=a"(ret), "=q"(carry)
        : "0"(sysNum), "D"((int64_t)fd), "S"(req), "d"(arg)
        : "rcx", "r11", "memory"
    );
    return carry ? -((int)ret) : (int)ret;
}

static bool applyFanThreshold(int tempC, bool showToastMsg) {
    if (tempC < 60) tempC = 60;
    if (tempC > 80) tempC = 80;
    int fd = open("/dev/icc_fan", O_RDONLY, 0);
    if (fd < 0) fd = open("/dev/icc_fan", O_RDWR, 0);
    if (fd < 0) {
        g_fanLastRet = -errno;
        g_fanSupported = false;
        if (showToastMsg) {
            char msg[128];
            snprintf(msg, sizeof(msg), "FAN ERR: /dev/icc_fan OPEN FAILED (%d)", errno);
            setToast(msg, true, 4500);
        }
        return false;
    }
    uint8_t data[10];
    memset(data, 0, sizeof(data));
    data[5] = (uint8_t)tempC;
    data[9] = 0x08;
    int ret = orbisIoctl(fd, 0xC01C8F07UL, data);
    close(fd);
    g_fanLastRet = ret;
    if (ret == 0) {
        g_fanSupported = true;
        g_fanTargetC = tempC;
        saveConfig();
        if (showToastMsg) {
            char msg[128];
            snprintf(msg, sizeof(msg), "FAN THRESHOLD SET TO %d C (SAVED)", tempC);
            setToast(msg, false, 3500);
        }
        return true;
    } else {
        if (showToastMsg) {
            char msg[128];
            snprintf(msg, sizeof(msg), "FAN IOCTL FAILED: 0X%08X", (unsigned int)ret);
            setToast(msg, true, 4500);
        }
        return false;
    }
}

static void cycleFanPreset(int dir) {
    int cur = 4;
    for (int i = 0; i < 5; i++) {
        if (FAN_PRESETS[i] == g_fanTargetC) { cur = i; break; }
    }
    cur = (cur + dir + 5) % 5;
    applyFanThreshold(FAN_PRESETS[cur], true);
}

static int installPkgFile(const char* pkgPath) {
    if (!pkgPath || !pkgPath[0]) return -1;

    // Temporarily elevate ucred auth_id to ShellCore (0x3800000000000010) per Flatz method
    struct jbc_cred origCred, elevCred;
    bool haveCred = (jbc_get_cred(&origCred) == 0);
    if (haveCred) {
        elevCred = origCred;
        elevCred.uid = 0;
        elevCred.ruid = 0;
        elevCred.svuid = 0;
        elevCred.rgid = 0;
        elevCred.svgid = 0;
        elevCred.prison = jbc_get_prison0();
        elevCred.rdir = jbc_get_rootvnode();
        elevCred.cdir = elevCred.rdir;
        elevCred.jdir = 0;
        elevCred.sceProcType = 0x3800000000000010ULL; // ShellCore auth_id
        elevCred.sonyCred    = 0xFFFFFFFFFFFFFFFFULL;
        elevCred.sceProcCap  = 0xFFFFFFFFFFFFFFFFULL;
        jbc_set_cred(&elevCred);
    }

    int mod = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) mod = sceKernelLoadStartModule("libSceAppInstUtil.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) {
        if (haveCred) jbc_set_cred(&origCred);
        char msg[160]; snprintf(msg, sizeof(msg), "APPINSTUTIL LOAD ERR: 0X%08X", (unsigned int)mod);
        setToast(msg, true, 6000);
        return mod;
    }

    void *symInit = nullptr, *symInstall = nullptr;
    sceKernelDlsym(mod, "sceAppInstUtilInitialize", &symInit);
    sceKernelDlsym(mod, "sceAppInstUtilAppInstallPkg", &symInstall);
    if (!symInstall) {
        if (haveCred) jbc_set_cred(&origCred);
        setToast("ERR: sceAppInstUtilAppInstallPkg NOT FOUND", true, 6000);
        return -2;
    }

    int initRet = 0;
    if (symInit) initRet = ((AppInstInitFn)symInit)();

    int ret = ((AppInstPkgFn)symInstall)(pkgPath, nullptr);
    // On PS4, /data/... is a symlink to /user/data/...; retry with real path if needed
    if (ret != 0 && strncmp(pkgPath, "/data/", 6) == 0) {
        char realPath[560];
        snprintf(realPath, sizeof(realPath), "/user%s", pkgPath);
        ret = ((AppInstPkgFn)symInstall)(realPath, nullptr);
    }

    if (haveCred) jbc_set_cred(&origCred);

    char msg[200];
    if (ret == 0) {
        snprintf(msg, sizeof(msg), "INSTALL STARTED: CHECK PS4 NOTIFICATIONS");
        setToast(msg, false, 6000);
        setWebLastEvent( "INSTALL OK: %s", pkgPath);
    } else if (initRet != 0) {
        snprintf(msg, sizeof(msg), "PKG FAIL 0X%08X (INIT 0X%08X)", (unsigned int)ret, (unsigned int)initRet);
        setToast(msg, true, 8000);
        setWebLastEvent( "PKG FAIL 0X%08X (INIT 0X%08X)", (unsigned int)ret, (unsigned int)initRet);
    } else {
        snprintf(msg, sizeof(msg), "PKG INSTALL FAILED: 0X%08X", (unsigned int)ret);
        setToast(msg, true, 8000);
        setWebLastEvent( "PKG FAIL 0X%08X", (unsigned int)ret);
    }
    return ret;
}

// ---------------------------------------------------------------------------
// REAL Embedded Android Web Control Panel (http://<PS4_IP>:8080)
// Non-blocking POSIX TCP server polled cleanly inside main() loop
// ---------------------------------------------------------------------------
typedef int (*NetCtlInitFn)(void);
typedef int (*NetCtlGetInfoFn)(int code, void* info);

typedef int (*NetInitFn)(void);
static bool g_netInitDone = false;

typedef int (*SysParamGetIntFn)(int paramId, int32_t* value);

static void detectPs4SystemLanguage() {
    if (g_langUserOverride >= 0) return;
    int mod = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) mod = sceKernelLoadStartModule("libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) return;
    void* sym = nullptr;
    sceKernelDlsym(mod, "sceSystemServiceParamGetInt", &sym);
    if (sym) {
        int32_t lang = 1;
        // 1 = ORBIS_SYSTEM_SERVICE_PARAM_ID_LANG, 21 = ORBIS_SYSTEM_PARAM_LANG_ARABIC
        if (((SysParamGetIntFn)sym)(1, &lang) == 0) {
            g_langAr = (lang == 21);
        }
    }
}

static const char* tr(const char* en, const char* ar) {
    return g_langAr ? ar : en;
}

static void ensureNetInitialized() {
    if (g_netInitDone) return;
    g_netInitDone = true;
    int netMod = sceKernelLoadStartModule("/system/common/lib/libSceNet.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (netMod < 0) netMod = sceKernelLoadStartModule("libSceNet.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (netMod >= 0) {
        void* symNetInit = nullptr;
        sceKernelDlsym(netMod, "sceNetInit", &symNetInit);
        if (symNetInit) ((NetInitFn)symNetInit)();
    }
}

static void refreshPs4IpAddress() {
    ensureNetInitialized();
    int mod = sceKernelLoadStartModule("/system/common/lib/libSceNetCtl.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) mod = sceKernelLoadStartModule("libSceNetCtl.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) return;
    void *symInit = nullptr, *symInfo = nullptr;
    sceKernelDlsym(mod, "sceNetCtlInit", &symInit);
    sceKernelDlsym(mod, "sceNetCtlGetInfo", &symInfo);
    if (symInit) ((NetCtlInitFn)symInit)();
    if (symInfo) {
        uint8_t infoBuf[256];
        memset(infoBuf, 0, sizeof(infoBuf));
        // 14 = SCE_NET_CTL_INFO_IP_ADDRESS
        int rc = ((NetCtlGetInfoFn)symInfo)(14, infoBuf);
        if (rc == 0 && infoBuf[0] != 0) {
            infoBuf[sizeof(infoBuf) - 1] = 0;
            snprintf(g_ps4IpStr, sizeof(g_ps4IpStr), "%s", (const char*)infoBuf);
        }
    }
}

static void* webServerThreadFunc(void* arg);

static void stopWebServer() {
    g_webStopReq.store(true);
    int lfd = g_webListenFd;
    g_webListenFd = -1;
    if (lfd >= 0) close(lfd);
    if (g_webThreadStarted) {
        pthread_join(g_webThread, nullptr);
        g_webThreadStarted = false;
    }
    g_webRunning.store(false);
    setWebLastEvent("STOPPED");
}

static bool startWebServer() {
    stopWebServer();
    refreshPs4IpAddress();
    mkdirRecursive(WEB_UPLOAD_DIR);

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        setWebLastEvent("SOCKET ERR %d", errno);
        return false;
    }
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)WEB_PORT);

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        setWebLastEvent("BIND ERR %d", errno);
        close(fd);
        return false;
    }
    if (listen(fd, 8) < 0) {
        setWebLastEvent("LISTEN ERR %d", errno);
        close(fd);
        return false;
    }

    g_webListenFd = fd;
    g_webStopReq.store(false);
    g_webRunning.store(true);
    if (pthread_create(&g_webThread, nullptr, webServerThreadFunc, nullptr) != 0) {
        close(fd);
        g_webListenFd = -1;
        g_webRunning.store(false);
        setWebLastEvent("THREAD ERR");
        return false;
    }
    g_webThreadStarted = true;
    setWebLastEvent("RUNNING");
    return true;
}

static void urlDecode(char* dst, size_t dstSz, const char* src) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 1 < dstSz; i++) {
        if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            char hx[3] = {src[i + 1], src[i + 2], '\0'};
            dst[j++] = (char)strtol(hx, nullptr, 16);
            i += 2;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
        } else {
            dst[j++] = src[i];
        }
    }
    dst[j] = '\0';
}

static void sanitizeUploadName(char* name) {
    // Strip any path separators to keep uploads strictly inside /data
    const char* base = strrchr(name, '/');
    const char* base2 = strrchr(name, '\\');
    const char* start = name;
    if (base && base + 1 > start) start = base + 1;
    if (base2 && base2 + 1 > start) start = base2 + 1;
    if (start != name) memmove(name, start, strlen(start) + 1);
    for (size_t i = 0; name[i]; i++) {
        char c = name[i];
        if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-' || c == ' ')) name[i] = '_';
    }
    if (!name[0]) strcpy(name, "upload.bin");
}

static bool getQueryParam(const char* query, const char* key, char* out, size_t outSz) {
    size_t klen = strlen(key);
    const char* p = query;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char* val = p + klen + 1;
            const char* amp = strchr(val, '&');
            size_t len = amp ? (size_t)(amp - val) : strlen(val);
            if (len >= outSz) len = outSz - 1;
            char raw[3072];
            if (len >= sizeof(raw)) len = sizeof(raw) - 1;
            memcpy(raw, val, len);
            raw[len] = '\0';
            urlDecode(out, outSz, raw);
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return false;
}

static void sendAll(int fd, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

static bool rpiSendAll(int fd, const char* data, size_t len, size_t* sentOut) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n == 0) errno = EPIPE;
        if (sentOut) *sentOut = sent;
        return false;
    }
    if (sentOut) *sentOut = sent;
    return true;
}

static bool rpiHeaderValueContainsIgnoreCase(const char* start, const char* end, const char* token) {
    if (!start || !end || !token) return false;
    size_t tokenLen = strlen(token);
    if (!tokenLen || end < start || (size_t)(end - start) < tokenLen) return false;
    for (const char* p = start; (size_t)(end - p) >= tokenLen; ++p) {
        size_t i = 0;
        while (i < tokenLen && tolower((unsigned char)p[i]) == tolower((unsigned char)token[i])) ++i;
        if (i == tokenLen) return true;
    }
    return false;
}

static bool rpiReadHttpResponse(int fd, char* response, size_t capacity, int* statusCode, int* savedErr) {
    if (!response || capacity < 16 || !statusCode || !savedErr) return false;
    response[0] = '\0';
    *statusCode = 0;
    *savedErr = 0;
    size_t used = 0;
    size_t headerBytes = 0;
    long long contentLength = -1;
    bool chunked = false;
    while (used + 1 < capacity) {
        ssize_t n = recv(fd, response + used, capacity - used - 1, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            *savedErr = errno;
            return false;
        }
        if (n == 0) {
            if (!headerBytes) { *savedErr = ECONNRESET; return false; }
            if (contentLength >= 0 && used < headerBytes + (size_t)contentLength) { *savedErr = ECONNRESET; return false; }
            if (chunked && strncmp(response + headerBytes, "0\r\n\r\n", 5) != 0 &&
                !strstr(response + headerBytes, "\r\n0\r\n\r\n")) { *savedErr = ECONNRESET; return false; }
            return true;
        }
        used += (size_t)n;
        response[used] = '\0';

        char* headerEnd = strstr(response, "\r\n\r\n");
        if (!headerEnd) continue;
        headerBytes = (size_t)(headerEnd + 4 - response);
        if (*statusCode == 0) {
            int parsedStatus = 0;
            if (sscanf(response, "HTTP/%*s %d", &parsedStatus) == 1) *statusCode = parsedStatus;
            char* line = strstr(response, "\r\n");
            if (line) {
                line += 2;
                while (line < headerEnd) {
                    char* lineEnd = strstr(line, "\r\n");
                    if (!lineEnd || lineEnd > headerEnd) lineEnd = headerEnd;
                    if ((size_t)(lineEnd - line) >= 15 && strncasecmp(line, "Content-Length:", 15) == 0) {
                        contentLength = strtoll(line + 15, nullptr, 10);
                    } else if ((size_t)(lineEnd - line) >= 18 && strncasecmp(line, "Transfer-Encoding:", 18) == 0 &&
                               rpiHeaderValueContainsIgnoreCase(line + 18, lineEnd, "chunked")) {
                        chunked = true;
                    }
                    line = lineEnd + 2;
                }
            }
        }
        if (contentLength > (long long)(capacity - headerBytes)) {
            *savedErr = EMSGSIZE;
            return false;
        }
        if (contentLength >= 0 && used >= headerBytes + (size_t)contentLength) return true;
        if (chunked && (strncmp(response + headerBytes, "0\r\n\r\n", 5) == 0 ||
                        strstr(response + headerBytes, "\r\n0\r\n\r\n"))) return true;
        if (contentLength == 0) return true;
    }
    *savedErr = EMSGSIZE;
    return false;
}

static void sendHttpResponse(int fd, const char* status, const char* contentType, const char* body, size_t bodyLen) {
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type, X-Filename\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        status, contentType, bodyLen);
    if (hlen > 0) sendAll(fd, hdr, (size_t)hlen);
    if (body && bodyLen > 0) sendAll(fd, body, bodyLen);
}

// ---------------------------------------------------------------------------
// Direct HTTP/HTTPS URL downloader -> /data/<file>.pkg (libSceHttp + libSceSsl)
// ---------------------------------------------------------------------------
typedef int (*NetPoolCreateFn)(const char* name, int size, int flags);
typedef int (*SslInitFn)(size_t poolSize);
typedef int (*HttpInitFn)(int libnetMemId, int libsslCtxId, size_t poolSize);
typedef int (*HttpCreateTplFn)(int httpCtxId, const char* userAgent, int httpVer, int isAutoProxyConf);
typedef int (*HttpCreateConnFn)(int tplId, const char* url, int enableKeepalive);
typedef int (*HttpCreateReqFn)(int connId, int method, const char* url, uint64_t contentLength);
typedef int (*HttpSendReqFn)(int reqId, const void* postData, size_t size);
typedef int (*HttpGetStatusFn)(int reqId, int* statusCode);
typedef int (*HttpGetContentLenFn)(int reqId, int* result, uint64_t* contentLength);
typedef int (*HttpReadDataFn)(int reqId, void* data, size_t size);
typedef int (*HttpDeleteIdFn)(int id);
typedef int (*HttpSetAutoRedirFn)(int id, int isEnable);
typedef int (*HttpsDisableOptFn)(int id, uint32_t sslFlags);
typedef int (*HttpsSslCbFn)(int libsslId, unsigned int verifyErr, void* const sslCert[], int certNum, void* userArg);
typedef int (*HttpsSetSslCbFn)(int id, HttpsSslCbFn cb, void* userArg);

static int nexoraAllowSslCb(int libsslId, unsigned int verifyErr, void* const sslCert[], int certNum, void* userArg) {
    (void)libsslId; (void)verifyErr; (void)sslCert; (void)certNum; (void)userArg;
    return 0; // Allow modern HTTPS certs whose root CA is missing on older PS4 firmwares
}

// Live download progress state (polled by Web Panel /api/status and PS4 UI)
static NexoraAtomic<bool> g_dlActive(false);
static NexoraAtomic<bool> g_dlThreadBusy(false);
static NexoraAtomic<uint64_t> g_dlBytes(0);
static NexoraAtomic<uint64_t> g_dlTotal(0);
static char g_dlName[160] = "";
static char g_dlStage[96] = "IDLE";
static NexoraAtomic<uint64_t> g_dlSpeedBits(0);
static inline void setDlSpeed(double mbps) { uint64_t b = 0; memcpy(&b, &mbps, sizeof(b)); g_dlSpeedBits.store(b); }
static inline double getDlSpeed() { uint64_t b = g_dlSpeedBits.load(); double d = 0.0; memcpy(&d, &b, sizeof(d)); return d; }
static NexoraAtomic<int> g_dlEtaSec(0);
static NexoraAtomic<bool> g_dlResumed(false);
static const int MAX_DL_QUEUE = 16;
static char g_dlQueue[MAX_DL_QUEUE][1024];
static int g_dlQueueCount = 0;

static void setDlStage(const char* fmt, ...) {
    char tmp[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_stateMutex);
    snprintf(g_dlStage, sizeof(g_dlStage), "%s", tmp);
    pthread_mutex_unlock(&g_stateMutex);
}

static int nexoraConnectWithTimeout(int fd, const struct sockaddr* addr, socklen_t addrlen, int timeoutSec) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(fd, addr, addrlen);
    if (rc < 0 && errno == EINPROGRESS) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv;
        tv.tv_sec = timeoutSec;
        tv.tv_usec = 0;
        rc = select(fd + 1, nullptr, &wfds, nullptr, &tv);
        if (rc > 0) {
            int soErr = 0;
            socklen_t soLen = sizeof(soErr);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &soLen) == 0 && soErr == 0) {
                rc = 0;
            } else {
                rc = -1;
            }
        } else {
            rc = -1;
        }
    }
    if (flags >= 0) fcntl(fd, F_SETFL, flags);
    return rc;
}

// Hardware entropy callback required by MBEDTLS_ENTROPY_HARDWARE_ALT on OpenOrbis PS4
extern "C" int mbedtls_hardware_poll(void* data, unsigned char* output, size_t len, size_t* olen) {
    (void)data;
    size_t got = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        while (got < len) {
            ssize_t r = read(fd, output + got, len - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        close(fd);
    }
    if (got < len) {
        struct timeval tv;
        gettimeofday(&tv, nullptr);
        uint64_t seed = ((uint64_t)tv.tv_sec * 1000000ULL) ^ (uint64_t)tv.tv_usec ^ (uint64_t)(uintptr_t)output ^ (uint64_t)len;
        while (got < len) {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            output[got++] = (unsigned char)(seed & 0xFF);
        }
    }
    if (olen) *olen = len;
    return 0;
}

typedef int (*NetResolverCreateFn)(const char* name, int memid, int flags);
typedef int (*NetResolverStartNtoaFn)(int rid, const char* hostname, struct in_addr* addr, int timeout, int retry, int flags);
typedef int (*NetResolverDestroyFn)(int rid);

static int nexoraResolveHost(const char* host, struct in_addr* outAddr) {
    if (!host || !outAddr) return -1;
    if (inet_pton(AF_INET, host, outAddr) == 1) return 0;

    // 1) Native PS4 DNS via libSceNet.sprx
    ensureNetInitialized();
    int netMod = sceKernelLoadStartModule("/system/common/lib/libSceNet.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (netMod < 0) netMod = sceKernelLoadStartModule("libSceNet.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (netMod >= 0) {
        void *sPool = nullptr, *sCreate = nullptr, *sStart = nullptr, *sDestroy = nullptr;
        sceKernelDlsym(netMod, "sceNetPoolCreate", &sPool);
        sceKernelDlsym(netMod, "sceNetResolverCreate", &sCreate);
        sceKernelDlsym(netMod, "sceNetResolverStartNtoa", &sStart);
        sceKernelDlsym(netMod, "sceNetResolverDestroy", &sDestroy);
        static int s_dnsPoolId = -1;
        if (s_dnsPoolId < 0 && sPool) {
            s_dnsPoolId = ((NetPoolCreateFn)sPool)("nexora_dns", 64 * 1024, 0);
        }
        if (s_dnsPoolId >= 0 && sCreate && sStart && sDestroy) {
            int rid = ((NetResolverCreateFn)sCreate)("nexora_res", s_dnsPoolId, 0);
            if (rid >= 0) {
                struct in_addr resolved;
                memset(&resolved, 0, sizeof(resolved));
                int r = ((NetResolverStartNtoaFn)sStart)(rid, host, &resolved, 10 * 1000 * 1000, 3, 0);
                ((NetResolverDestroyFn)sDestroy)(rid);
                if (r == 0 && resolved.s_addr != 0) {
                    *outAddr = resolved;
                    return 0;
                }
            }
        }
    }

    // 2) Fallback POSIX getaddrinfo
    struct addrinfo hints, *res = nullptr;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, nullptr, &hints, &res) == 0 && res) {
        struct sockaddr_in* sin = (struct sockaddr_in*)res->ai_addr;
        *outAddr = sin->sin_addr;
        freeaddrinfo(res);
        return 0;
    }
    if (res) freeaddrinfo(res);
    return -1;
}

static int nexoraTlsSend(void* ctx, const unsigned char* buf, size_t len) {
    int fd = *(int*)ctx;
    ssize_t ret = send(fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return (int)ret;
}

static int nexoraTlsRecv(void* ctx, unsigned char* buf, size_t len) {
    int fd = *(int*)ctx;
    ssize_t ret = recv(fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return (int)ret;
}

static int nexoraStrnicmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
    return 0;
}

static bool nexoraParseUrl(const char* url, bool* outHttps, char* outHost, size_t hostSz, int* outPort, char* outPath, size_t pathSz) {
    if (!url || !outHttps || !outHost || !outPort || !outPath) return false;
    const char* p = url;
    if (strncmp(p, "https://", 8) == 0) {
        *outHttps = true;
        *outPort = 443;
        p += 8;
    } else if (strncmp(p, "http://", 7) == 0) {
        *outHttps = false;
        *outPort = 80;
        p += 7;
    } else {
        return false;
    }

    const char* slash = strchr(p, '/');
    const char* qmark = strchr(p, '?');
    const char* hostEnd = slash;
    if (!hostEnd || (qmark && qmark < hostEnd)) hostEnd = qmark;
    if (!hostEnd) hostEnd = p + strlen(p);

    const char* colon = (const char*)memchr(p, ':', (size_t)(hostEnd - p));
    size_t hlen = colon ? (size_t)(colon - p) : (size_t)(hostEnd - p);
    if (hlen == 0 || hlen >= hostSz) return false;
    memcpy(outHost, p, hlen);
    outHost[hlen] = '\0';

    if (colon) {
        int port = atoi(colon + 1);
        if (port > 0 && port <= 65535) *outPort = port;
    }

    if (*hostEnd == '/') {
        snprintf(outPath, pathSz, "%s", hostEnd);
    } else if (*hostEnd == '?') {
        snprintf(outPath, pathSz, "/%s", hostEnd);
    } else {
        snprintf(outPath, pathSz, "/");
    }
    return true;
}

static bool nexoraBufferedWrite(int fd, uint8_t* wbuf, size_t* wpos, size_t wcap, const uint8_t* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t space = wcap - *wpos;
        size_t take = (len - off < space) ? (len - off) : space;
        memcpy(wbuf + *wpos, data + off, take);
        *wpos += take;
        off += take;
        if (*wpos == wcap) {
            size_t flushed = 0;
            while (flushed < *wpos) {
                ssize_t w = write(fd, wbuf + flushed, *wpos - flushed);
                if (w <= 0) return false;
                flushed += (size_t)w;
            }
            *wpos = 0;
        }
    }
    return true;
}

static bool nexoraFlushWrite(int fd, uint8_t* wbuf, size_t* wpos) {
    size_t flushed = 0;
    while (flushed < *wpos) {
        ssize_t w = write(fd, wbuf + flushed, *wpos - flushed);
        if (w <= 0) return false;
        flushed += (size_t)w;
    }
    *wpos = 0;
    return true;
}

static int nexoraStreamRead(int fd, bool useHttps, mbedtls_ssl_context* ssl, uint8_t* buf, size_t sz) {
    if (!useHttps) {
        ssize_t r = recv(fd, buf, sz, 0);
        return (int)r;
    }
    while (true) {
        int r = mbedtls_ssl_read(ssl, buf, sz);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
        return r;
    }
}

static int nexoraStreamWriteAll(int fd, bool useHttps, mbedtls_ssl_context* ssl, const uint8_t* buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int w = 0;
        if (!useHttps) {
            w = (int)send(fd, buf + sent, len - sent, 0);
        } else {
            w = mbedtls_ssl_write(ssl, buf + sent, len - sent);
            if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        }
        if (w <= 0) return (w == 0) ? -1 : w;
        sent += (size_t)w;
    }
    return (int)sent;
}

static int downloadUrlToFile(const char* url, const char* destPath, uint64_t* outBytes, const char** outStage) {
    if (outBytes) *outBytes = 0;
    if (outStage) *outStage = "url_check";
    if (!url || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) return -1001;

    g_dlActive = true;
    g_dlBytes = 0;
    g_dlTotal = 0;
    const char* sl = strrchr(destPath, '/');
    pthread_mutex_lock(&g_stateMutex);
    snprintf(g_dlName, sizeof(g_dlName), "%s", sl ? (sl + 1) : destPath);
    pthread_mutex_unlock(&g_stateMutex);
    setDlStage( "INIT MBEDTLS");

    ensureNetInitialized();

    char curUrl[1024];
    snprintf(curUrl, sizeof(curUrl), "%s", url);

    char partPath[600];
    snprintf(partPath, sizeof(partPath), "%s.part", destPath);

    NexoraBufGuard dlWriteGuard(1024 * 1024); // 1 MB write coalescing buffer (per-call heap)
    NexoraBufGuard hdrGuard(32768);
    NexoraBufGuard rxGuard(32768);
    if (!dlWriteGuard.ptr || !hdrGuard.ptr || !rxGuard.ptr) {
        if (outStage) *outStage = "oom";
        g_dlActive.store(false); setDlStage("OOM");
        return -1005;
    }
    uint8_t* dlWriteBuf = dlWriteGuard.ptr;
    uint8_t* hdrBuf = hdrGuard.ptr;
    uint8_t* rxBuf = rxGuard.ptr;

    const int maxRedirects = 8;
    for (int hop = 0; hop <= maxRedirects; hop++) {
        bool isHttps = false;
        char host[256] = "";
        int port = 80;
        char path[1024] = "/";
        if (!nexoraParseUrl(curUrl, &isHttps, host, sizeof(host), &port, path, sizeof(path))) {
            if (outStage) *outStage = "url_parse";
            g_dlActive = false; setDlStage( "BAD URL");
            return -1001;
        }

        setDlStage( "DNS RESOLVE");
        struct in_addr addr;
        memset(&addr, 0, sizeof(addr));
        if (nexoraResolveHost(host, &addr) != 0) {
            if (outStage) *outStage = "dns_resolve";
            g_dlActive = false; setDlStage( "DNS ERR");
            return -2001;
        }

        setDlStage( "TCP CONNECT");
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            if (outStage) *outStage = "tcp_socket";
            g_dlActive = false; setDlStage( "SOCK ERR");
            return -2002;
        }

        int rcvBuf = 2 * 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvBuf, sizeof(rcvBuf));
        struct timeval tv;
        tv.tv_sec = 30;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        struct timeval tvSend;
        tvSend.tv_sec = 15;
        tvSend.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tvSend, sizeof(tvSend));

        struct sockaddr_in sin;
        memset(&sin, 0, sizeof(sin));
        sin.sin_family = AF_INET;
        sin.sin_port = htons((uint16_t)port);
        sin.sin_addr = addr;

        if (nexoraConnectWithTimeout(fd, (struct sockaddr*)&sin, sizeof(sin), 8) != 0) {
            close(fd);
            if (outStage) *outStage = "tcp_connect";
            g_dlActive = false; setDlStage( "CONNECT ERR");
            return -2003;
        }

        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context drbg;
        mbedtls_ssl_context ssl;
        mbedtls_ssl_config conf;
        bool tlsInited = false;

        if (isHttps) {
            setDlStage( "TLS HANDSHAKE");
            mbedtls_entropy_init(&entropy);
            mbedtls_ctr_drbg_init(&drbg);
            mbedtls_ssl_init(&ssl);
            mbedtls_ssl_config_init(&conf);
            tlsInited = true;

            const char* pers = "nexora_ps4_tls";
            int mret = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char*)pers, strlen(pers));
            if (mret != 0) {
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
                close(fd);
                if (outStage) *outStage = "tls_seed";
                g_dlActive = false; setDlStage( "TLS SEED %d", mret);
                return mret;
            }

            mret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
            if (mret != 0) {
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
                close(fd);
                if (outStage) *outStage = "tls_config";
                g_dlActive = false; setDlStage( "TLS CFG %d", mret);
                return mret;
            }

            mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
            mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);

            mret = mbedtls_ssl_setup(&ssl, &conf);
            if (mret == 0) mret = mbedtls_ssl_set_hostname(&ssl, host); // SNI for modern CDNs/GitHub/Cloudflare
            if (mret != 0) {
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
                close(fd);
                if (outStage) *outStage = "tls_setup";
                g_dlActive = false; setDlStage( "TLS SETUP %d", mret);
                return mret;
            }

            mbedtls_ssl_set_bio(&ssl, &fd, nexoraTlsSend, nexoraTlsRecv, nullptr);

            while ((mret = mbedtls_ssl_handshake(&ssl)) != 0) {
                if (mret != MBEDTLS_ERR_SSL_WANT_READ && mret != MBEDTLS_ERR_SSL_WANT_WRITE) {
                    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                    mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
                    close(fd);
                    if (outStage) *outStage = "tls_handshake";
                    g_dlActive = false; setDlStage( "TLS ERR %d", mret);
                    return mret;
                }
            }
        }

        // Send HTTP/1.1 GET request
        uint64_t resumeOffset = 0;
        int probeFd = open(partPath, O_RDONLY);
        if (probeFd >= 0) {
            off_t sz = lseek(probeFd, 0, SEEK_END);
            if (sz > 0) resumeOffset = (uint64_t)sz;
            close(probeFd);
        }
        char rangeHdr[96] = "";
        if (resumeOffset > 0) snprintf(rangeHdr, sizeof(rangeHdr), "Range: bytes=%llu-\r\n", (unsigned long long)resumeOffset);
        char reqBuf[1800];
        int reqLen = 0;
        if ((isHttps && port == 443) || (!isHttps && port == 80)) {
            reqLen = snprintf(reqBuf, sizeof(reqBuf),
                "GET %s HTTP/1.1\r\n"
                "Host: %s\r\n"
                "User-Agent: Mozilla/5.0 (PlayStation 4) NEXORA/1.04\r\n"
                "Accept: */*\r\n"
                "%s"
                "Connection: close\r\n\r\n",
                path, host, rangeHdr);
        } else {
            reqLen = snprintf(reqBuf, sizeof(reqBuf),
                "GET %s HTTP/1.1\r\n"
                "Host: %s:%d\r\n"
                "User-Agent: Mozilla/5.0 (PlayStation 4) NEXORA/1.04\r\n"
                "Accept: */*\r\n"
                "%s"
                "Connection: close\r\n\r\n",
                path, host, port, rangeHdr);
        }

        if (nexoraStreamWriteAll(fd, isHttps, &ssl, (const uint8_t*)reqBuf, (size_t)reqLen) <= 0) {
            if (tlsInited) {
                mbedtls_ssl_close_notify(&ssl);
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
            }
            close(fd);
            if (outStage) *outStage = "http_send";
            g_dlActive = false; setDlStage( "SEND ERR");
            return -2004;
        }

        // Read response headers
        setDlStage( "READING HEADERS");
        size_t hlen = 0;
        size_t hdrEndPos = 0;
        while (hlen < 32768 - 1) {
            int r = nexoraStreamRead(fd, isHttps, &ssl, hdrBuf + hlen, 32768 - 1 - hlen);
            if (r <= 0) break;
            hlen += (size_t)r;
            hdrBuf[hlen] = '\0';
            char* endp = strstr((char*)hdrBuf, "\r\n\r\n");
            if (endp) {
                hdrEndPos = (size_t)(endp - (char*)hdrBuf) + 4;
                break;
            }
        }
        if (hdrEndPos == 0) {
            if (tlsInited) {
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
            }
            close(fd);
            if (outStage) *outStage = "http_headers";
            g_dlActive = false; setDlStage( "BAD HEADERS");
            return -2005;
        }

        // Parse status code
        int status = 0;
        char* sp = strchr((char*)hdrBuf, ' ');
        if (sp) status = atoi(sp + 1);

        // Parse headers line by line
        uint64_t contentLen = 0;
        bool hasContentLen = false;
        bool isChunked = false;
        char location[1024] = "";

        char* line = strstr((char*)hdrBuf, "\r\n");
        while (line && (size_t)(line - (char*)hdrBuf) + 2 < hdrEndPos) {
            line += 2;
            char* next = strstr(line, "\r\n");
            if (!next || next == line) break;
            size_t llen = (size_t)(next - line);
            if (llen > 15 && nexoraStrnicmp(line, "Content-Length:", 15) == 0) {
                const char* v = line + 15;
                while (*v == ' ' || *v == '\t') v++;
                contentLen = strtoull(v, nullptr, 10);
                hasContentLen = true;
            } else if (llen > 18 && nexoraStrnicmp(line, "Transfer-Encoding:", 18) == 0) {
                const char* v = line + 18;
                if (strstr(v, "chunked") || strstr(v, "Chunked")) isChunked = true;
            } else if (llen > 9 && nexoraStrnicmp(line, "Location:", 9) == 0) {
                const char* v = line + 9;
                while (*v == ' ' || *v == '\t') v++;
                size_t vl = (size_t)(next - v);
                if (vl >= sizeof(location)) vl = sizeof(location) - 1;
                memcpy(location, v, vl);
                location[vl] = '\0';
            }
            line = next;
        }

        // Follow HTTP redirects (301/302/303/307/308)
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && location[0] != '\0') {
            if (tlsInited) {
                mbedtls_ssl_close_notify(&ssl);
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
            }
            close(fd);
            if (strncmp(location, "http://", 7) == 0 || strncmp(location, "https://", 8) == 0) {
                snprintf(curUrl, sizeof(curUrl), "%s", location);
            } else if (location[0] == '/') {
                if ((isHttps && port == 443) || (!isHttps && port == 80)) {
                    snprintf(curUrl, sizeof(curUrl), "%s://%s%s", isHttps ? "https" : "http", host, location);
                } else {
                    snprintf(curUrl, sizeof(curUrl), "%s://%s:%d%s", isHttps ? "https" : "http", host, port, location);
                }
            } else {
                snprintf(curUrl, sizeof(curUrl), "%s://%s/%s", isHttps ? "https" : "http", host, location);
            }
            setDlStage( "REDIRECT %d", status);
            continue;
        }

        if (status == 416 && resumeOffset > 0) {
            unlink(destPath);
            if (rename(partPath, destPath) == 0) {
                if (tlsInited) { mbedtls_ssl_close_notify(&ssl); mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy); }
                close(fd);
                if (outBytes) *outBytes = resumeOffset;
                g_dlActive.store(false); g_dlBytes.store(resumeOffset); g_dlTotal.store(resumeOffset); setDlStage("DONE");
                return 0;
            }
        }

        if (status < 200 || status >= 300) {
            if (tlsInited) {
                mbedtls_ssl_close_notify(&ssl);
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
            }
            close(fd);
            if (outStage) *outStage = "http_status";
            g_dlActive.store(false); setDlStage("HTTP %d", status);
            return -(status > 0 ? status : 2006);
        }

        bool resuming = (status == 206 && resumeOffset > 0);
        g_dlResumed.store(resuming);
        uint64_t baseOffset = resuming ? resumeOffset : 0;
        if (hasContentLen) g_dlTotal.store(resuming ? (baseOffset + contentLen) : contentLen);
        else g_dlTotal.store(0);
        int outFd = resuming ? open(partPath, O_WRONLY | O_APPEND, 0666) : open(partPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (outFd < 0) {
            if (tlsInited) {
                mbedtls_ssl_close_notify(&ssl);
                mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
                mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
            }
            close(fd);
            if (outStage) *outStage = "open_dest";
            g_dlActive = false; setDlStage( "FILE OPEN ERR");
            return -1004;
        }

        setDlStage( resuming ? "RESUMING" : "DOWNLOADING");
        struct timeval dlStartTv; gettimeofday(&dlStartTv, nullptr);
        setDlSpeed(0.0); g_dlEtaSec = 0;
        size_t wpos = 0;
        uint64_t total = 0;
        bool writeOk = true;
        int readErr = 0;

        // Initial body bytes already read alongside headers
        const uint8_t* initBody = hdrBuf + hdrEndPos;
        size_t initLen = hlen - hdrEndPos;

        if (!isChunked) {
            if (initLen > 0) {
                if (!nexoraBufferedWrite(outFd, dlWriteBuf, &wpos, 1024 * 1024, initBody, initLen)) writeOk = false;
                else { total += initLen; g_dlBytes.store(baseOffset + total); }
            }
            while (writeOk && (!hasContentLen || total < contentLen)) {
                size_t want = 32768;
                if (hasContentLen && (contentLen - total) < want) want = (size_t)(contentLen - total);
                int r = nexoraStreamRead(fd, isHttps, &ssl, rxBuf, want);
                if (r < 0) { readErr = r; break; }
                if (r == 0) break;
                if (!nexoraBufferedWrite(outFd, dlWriteBuf, &wpos, 1024 * 1024, rxBuf, (size_t)r)) { writeOk = false; break; }
                total += (uint64_t)r;
                g_dlBytes = baseOffset + total;
                struct timeval nowTv; gettimeofday(&nowTv, nullptr);
                double elapsed = (double)(nowTv.tv_sec - dlStartTv.tv_sec) + (double)(nowTv.tv_usec - dlStartTv.tv_usec) / 1000000.0;
                if (elapsed > 0.25) {
                    setDlSpeed(((double)total / 1048576.0) / elapsed);
                    if (g_dlTotal > g_dlBytes && getDlSpeed() > 0.01) g_dlEtaSec = (int)(((double)(g_dlTotal - g_dlBytes) / 1048576.0) / getDlSpeed());
                }
            }
        } else {
            // Simple chunked transfer-encoding decoder
            size_t avail = initLen;
            if (avail > 32768) avail = 32768;
            if (avail > 0) memcpy(rxBuf, initBody, avail);
            size_t pos = 0;
            auto refill = [&]() -> int {
                if (pos > 0 && pos < avail) {
                    memmove(rxBuf, rxBuf + pos, avail - pos);
                    avail -= pos;
                    pos = 0;
                } else if (pos >= avail) {
                    avail = 0; pos = 0;
                }
                if (avail >= 32768 - 1) return 1;
                int r = nexoraStreamRead(fd, isHttps, &ssl, rxBuf + avail, 32768 - 1 - avail);
                if (r > 0) { avail += (size_t)r; return r; }
                return r;
            };
            while (writeOk) {
                char szLine[64];
                size_t slen = 0;
                bool gotNl = false;
                while (!gotNl && slen < sizeof(szLine) - 1) {
                    if (pos >= avail) {
                        int rr = refill();
                        if (rr <= 0) { readErr = rr; goto chunk_done; }
                    }
                    char c = (char)rxBuf[pos++];
                    if (c == '\n') { gotNl = true; break; }
                    if (c != '\r') szLine[slen++] = c;
                }
                szLine[slen] = '\0';
                char* semi = strchr(szLine, ';');
                if (semi) *semi = '\0';
                uint64_t chunkSz = strtoull(szLine, nullptr, 16);
                if (chunkSz == 0) break;
                uint64_t rem = chunkSz;
                while (rem > 0 && writeOk) {
                    if (pos >= avail) {
                        int rr = refill();
                        if (rr <= 0) { readErr = rr; goto chunk_done; }
                    }
                    size_t take = (avail - pos < rem) ? (avail - pos) : (size_t)rem;
                    if (!nexoraBufferedWrite(outFd, dlWriteBuf, &wpos, 1024 * 1024, rxBuf + pos, take)) { writeOk = false; break; }
                    pos += take;
                    rem -= take;
                    total += take;
                    g_dlBytes = total;
                }
                // Consume trailing CRLF after chunk payload
                for (int skip = 0; skip < 2; skip++) {
                    if (pos >= avail) {
                        int rr = refill();
                        if (rr <= 0) goto chunk_done;
                    }
                    pos++;
                }
            }
chunk_done:;
        }

        if (writeOk) writeOk = nexoraFlushWrite(outFd, dlWriteBuf, &wpos);
        fsync(outFd);
        close(outFd);

        if (tlsInited) {
            mbedtls_ssl_close_notify(&ssl);
            mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
        }
        close(fd);

        bool incomplete = (hasContentLen && total < contentLen);
        if (!writeOk || readErr < 0 || incomplete || total == 0) {
            if (!incomplete && readErr >= 0) unlink(partPath); // Keep .part for Resume on network drop!
            if (outStage) *outStage = !writeOk ? "disk_write" : (readErr < 0 ? "stream_read" : (incomplete ? "incomplete" : "empty_file"));
            g_dlActive = false;
            setDlStage( incomplete ? "INCOMPLETE" : (readErr < 0 ? "READ ERR" : "WRITE ERR"));
            return readErr < 0 ? readErr : -2007;
        }

        unlink(destPath);
        if (rename(partPath, destPath) != 0) {
            if (outStage) *outStage = "rename";
            g_dlActive = false; setDlStage( "RENAME ERR");
            return -2008;
        }

        if (outBytes) *outBytes = baseOffset + total;
        g_dlActive = false; g_dlEtaSec = 0;
        setDlStage( "DONE");
        return 0;
    }

    if (outStage) *outStage = "too_many_redirects";
    g_dlActive = false; setDlStage( "MAX REDIR");
    return -2009;
}

static bool computeFileSha256(const char* path, char outHex[65], uint64_t* outSize) {
    if (outSize) *outSize = 0;
    if (!path || !outHex) return false;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    NexoraBufGuard sbufGuard(256 * 1024);
    if (!sbufGuard.ptr) { close(fd); return false; }
    uint8_t* sbuf = sbufGuard.ptr;
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts_ret(&ctx, 0); // 0 = SHA-256
    uint64_t total = 0;
    ssize_t r;
    while ((r = read(fd, sbuf, 256 * 1024)) > 0) {
        mbedtls_sha256_update_ret(&ctx, sbuf, (size_t)r);
        total += (uint64_t)r;
    }
    close(fd);
    if (r < 0) { mbedtls_sha256_free(&ctx); return false; }
    unsigned char hash[32];
    mbedtls_sha256_finish_ret(&ctx, hash);
    mbedtls_sha256_free(&ctx);
    static const char* hx = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        outHex[i * 2] = hx[(hash[i] >> 4) & 0xF];
        outHex[i * 2 + 1] = hx[hash[i] & 0xF];
    }
    outHex[64] = '\0';
    if (outSize) *outSize = total;
    return true;
}

static void cleanupPartFilesInDir(const char* dirPath, int* outCount, uint64_t* outBytes) {
    DIR* d = opendir(dirPath);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (ent->d_name[0] == '.') continue;
        size_t nl = strlen(ent->d_name);
        if (nl > 5 && strcmp(ent->d_name + nl - 5, ".part") == 0) {
            char full[600];
            snprintf(full, sizeof(full), "%s/%s", dirPath, ent->d_name);
            int fd = open(full, O_RDONLY);
            uint64_t fsz = 0;
            if (fd >= 0) {
                off_t sz = lseek(fd, 0, SEEK_END);
                if (sz > 0) fsz = (uint64_t)sz;
                close(fd);
            }
            if (unlink(full) == 0) {
                if (outCount) (*outCount)++;
                if (outBytes) (*outBytes) += fsz;
            }
        }
    }
    closedir(d);
}

static const char* nexoraMapFileDir(const char* key) {
    if (!key) return nullptr;
    if (strcmp(key, "pkgs") == 0) return NEXORA_PKGS_DIR;
    if (strcmp(key, "saves") == 0) return SAVE_BACKUP_INTERNAL;
    if (strcmp(key, "icons") == 0) return CUSTOM_ICONS_DIR;
    if (strcmp(key, "pics") == 0) return CUSTOM_PICS_DIR;
    if (strcmp(key, "uploads") == 0) return "/data/NEXORA/uploads";
    return nullptr;
}

static bool nexoraSafeFilename(const char* name) {
    if (!name || !name[0]) return false;
    if (strstr(name, "..") != nullptr) return false;
    if (strchr(name, '/') != nullptr || strchr(name, '\\') != nullptr) return false;
    return true;
}

static bool nexoraSafeAbsPath(const char* p) {
    if (!p || p[0] != '/') return false;
    if (strstr(p, "..") != nullptr || strchr(p, '\\') != nullptr) return false;
    if (strcmp(p, "/data") == 0 || strncmp(p, "/data/", 6) == 0) return true;
    if (strcmp(p, "/mnt/usb0") == 0 || strncmp(p, "/mnt/usb0/", 10) == 0) return true;
    return false;
}

static void nexoraNormalizePath(const char* in, char* out, size_t outSz) {
    snprintf(out, outSz, "%s", in ? in : "");
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/') { out[--len] = '\0'; }
}

static bool nexoraIsProtectedRoot(const char* p) {
    return (strcmp(p, "/data") == 0 || strcmp(p, "/mnt/usb0") == 0 || strcmp(p, "/data/NEXORA") == 0);
}

static void nexoraAppendJsonStr(char* dst, size_t dstSz, size_t* pos, const char* s) {
    if (!dst || !pos || *pos >= dstSz - 2) return;
    dst[(*pos)++] = '"';
    for (size_t i = 0; s && s[i] && *pos < dstSz - 8; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') { dst[(*pos)++] = '\\'; dst[(*pos)++] = (char)c; }
        else if (c == '\n') { dst[(*pos)++] = '\\'; dst[(*pos)++] = 'n'; }
        else if (c == '\r') { dst[(*pos)++] = '\\'; dst[(*pos)++] = 'r'; }
        else if (c == '\t') { dst[(*pos)++] = '\\'; dst[(*pos)++] = 't'; }
        else if (c >= 32) { dst[(*pos)++] = (char)c; }
    }
    if (*pos < dstSz - 1) dst[(*pos)++] = '"';
    dst[*pos] = '\0';
}

static const char* nexoraMimeForFile(const char* name) {
    const char* dot = strrchr(name, '.');
    if (!dot) return "application/octet-stream";
    if (icaseCmp(dot, ".png") == 0) return "image/png";
    if (icaseCmp(dot, ".jpg") == 0 || icaseCmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (icaseCmp(dot, ".bmp") == 0) return "image/bmp";
    if (icaseCmp(dot, ".txt") == 0 || icaseCmp(dot, ".log") == 0 || icaseCmp(dot, ".cfg") == 0) return "text/plain; charset=utf-8";
    if (icaseCmp(dot, ".json") == 0) return "application/json";
    if (icaseCmp(dot, ".html") == 0) return "text/html; charset=utf-8";
    return "application/octet-stream";
}

static void sendHttpFileStream(int cfd, const char* filePath, bool inlineMode) {
    int fd = open(filePath, O_RDONLY);
    if (fd < 0) {
        const char* err = "{\"ok\":false,\"error\":\"cannot open file\"}";
        sendHttpResponse(cfd, "404 Not Found", "application/json", err, strlen(err));
        return;
    }
    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz < 0) sz = 0;
    lseek(fd, 0, SEEK_SET);
    const char* base = strrchr(filePath, '/');
    const char* fname = (base && base[1]) ? (base + 1) : "file.bin";
    const char* mime = nexoraMimeForFile(fname);
    char hdr[768];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %lld\r\n"
        "Content-Disposition: %s; filename=\"%s\"\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        mime, (long long)sz, inlineMode ? "inline" : "attachment", fname);
    if (hlen > 0) sendAll(cfd, hdr, (size_t)hlen);
    NexoraBufGuard bg(128 * 1024);
    if (bg.ptr) {
        ssize_t r;
        while (!g_webStopReq.load() && (r = read(fd, bg.ptr, 128 * 1024)) > 0) {
            size_t sent = 0;
            while (sent < (size_t)r) {
                ssize_t w = send(cfd, bg.ptr + sent, (size_t)r - sent, 0);
                if (w <= 0) { close(fd); return; }
                sent += (size_t)w;
            }
        }
    }
    close(fd);
}

static bool fetchOtaLatestTag(char* outTag, size_t tagSz) {
    if (!outTag || tagSz < 4) return false;
    outTag[0] = '\0';
    struct in_addr addr;
    memset(&addr, 0, sizeof(addr));
    if (nexoraResolveHost("api.github.com", &addr) != 0) return false;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv; tv.tv_sec = 10; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sin; memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET; sin.sin_port = htons(443); sin.sin_addr = addr;
    if (nexoraConnectWithTimeout(fd, (struct sockaddr*)&sin, sizeof(sin), 6) != 0) { close(fd); return false; }

    mbedtls_entropy_context entropy; mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_context ssl; mbedtls_ssl_config conf;
    mbedtls_entropy_init(&entropy); mbedtls_ctr_drbg_init(&drbg);
    mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf);
    const char* pers = "nexora_ota";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char*)pers, strlen(pers)) != 0 ||
        mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy); close(fd); return false;
    }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ssl_setup(&ssl, &conf);
    mbedtls_ssl_set_hostname(&ssl, "api.github.com");
    mbedtls_ssl_set_bio(&ssl, &fd, nexoraTlsSend, nexoraTlsRecv, nullptr);
    int mr;
    while ((mr = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (mr != MBEDTLS_ERR_SSL_WANT_READ && mr != MBEDTLS_ERR_SSL_WANT_WRITE) {
            mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy); close(fd); return false;
        }
    }
    const char* req = "GET /repos/alwlqywlqy09-cell/ps4-mod-news/releases/latest HTTP/1.1\r\nHost: api.github.com\r\nUser-Agent: NEXORA-PS4/1.04\r\nConnection: close\r\n\r\n";
    nexoraStreamWriteAll(fd, true, &ssl, (const uint8_t*)req, strlen(req));
    NexoraBufGuard respGuard(16384);
    if (!respGuard.ptr) {
        mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy); close(fd); return false;
    }
    char* resp = (char*)respGuard.ptr;
    size_t pos = 0;
    while (pos < 16384 - 1) {
        int r = nexoraStreamRead(fd, true, &ssl, (uint8_t*)resp + pos, 16384 - 1 - pos);
        if (r <= 0) break;
        pos += (size_t)r;
    }
    resp[pos] = '\0';
    mbedtls_ssl_close_notify(&ssl);
    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
    close(fd);
    const char* p = strstr(resp, "\"tag_name\"");
    if (!p) return false;
    p = strchr(p + 10, '"');
    if (!p) return false;
    p++;
    const char* q = strchr(p, '"');
    if (!q || q == p) return false;
    size_t len = (size_t)(q - p);
    if (len >= tagSz) len = tagSz - 1;
    memcpy(outTag, p, len);
    outTag[len] = '\0';
    return true;
}

static void appendSaveJsonDir(const char* dirPath, const char* loc, char* out, size_t outSz, size_t* pos, bool* first) {
    DIR* d = opendir(dirPath);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (ent->d_name[0] == '.') continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dirPath, ent->d_name);
        if (!dirExists(full)) continue;
        int fc = 0; uint64_t tb = 0;
        measureDirRecursive(full, &fc, &tb, 0);
        int n = snprintf(out + *pos, outSz - *pos, "%s{\"id\":\"%s\",\"loc\":\"%s\",\"files\":%d,\"mb\":%.2f}",
            *first ? "" : ",", ent->d_name, loc, fc, (double)tb / (1024.0 * 1024.0));
        if (n > 0 && *pos + (size_t)n < outSz - 8) { *pos += (size_t)n; *first = false; }
    }
    closedir(d);
}

static void appendPkgJsonDir(const char* dirPath, char* out, size_t outSz, size_t* pos, bool* first) {
    DIR* d = opendir(dirPath);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (ent->d_name[0] == '.') continue;
        if (!isPkgFileName(ent->d_name)) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dirPath, ent->d_name);
        uint64_t sz = getFileSizeLseek(full);
        int n = snprintf(out + *pos, outSz - *pos, "%s{\"name\":\"%s\",\"path\":\"%s\",\"mb\":%.1f}",
            *first ? "" : ",", ent->d_name, full, (double)sz / (1024.0 * 1024.0));
        if (n > 0 && *pos + (size_t)n < outSz - 8) { *pos += (size_t)n; *first = false; }
    }
    closedir(d);
}

static void handleWebUpload(int cfd, const char* reqHdr, ssize_t hdrRead, const char* bodyStart, const char* filenameRaw, const char* targetDirRaw = nullptr) {
    char fname[256];
    snprintf(fname, sizeof(fname), "%s", filenameRaw);
    sanitizeUploadName(fname);

    // Parse Content-Length (case-insensitive)
    int64_t contentLen = -1;
    for (const char* p = reqHdr; *p; p++) {
        if ((p == reqHdr || p[-1] == '\n') &&
            (strncmp(p, "Content-Length:", 15) == 0 || strncmp(p, "content-length:", 15) == 0 ||
             strncmp(p, "Content-length:", 15) == 0)) {
            contentLen = strtoll(p + 15, nullptr, 10);
            break;
        }
    }

    if (strstr(reqHdr, "100-continue") || strstr(reqHdr, "100-Continue")) {
        const char* cont = "HTTP/1.1 100 Continue\r\n\r\n";
        sendAll(cfd, cont, strlen(cont));
    }

    bool isPkg = isPkgFileName(fname);
    char targetDir[512];
    if (targetDirRaw && targetDirRaw[0] && nexoraSafeAbsPath(targetDirRaw)) {
        nexoraNormalizePath(targetDirRaw, targetDir, sizeof(targetDir));
    } else {
        snprintf(targetDir, sizeof(targetDir), "%s", isPkg ? NEXORA_PKGS_DIR : WEB_UPLOAD_DIR);
    }
    mkdirRecursive(targetDir);
    char destPath[512], partPath[528];
    snprintf(destPath, sizeof(destPath), "%s/%s", targetDir, fname);
    snprintf(partPath, sizeof(partPath), "%s.part", destPath);

    int outFd = open(partPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (outFd < 0) {
        char err[160];
        int el = snprintf(err, sizeof(err), "{\"ok\":false,\"error\":\"open failed errno=%d\"}", errno);
        sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, (size_t)el);
        return;
    }

    // 1 MB RAM write coalescing buffer (per-upload heap so multiple requests never collide)
    const size_t WR_CAP = 1024 * 1024;
    NexoraBufGuard wrGuard(WR_CAP);
    if (!wrGuard.ptr) {
        close(outFd);
        unlink(partPath);
        const char* err = "{\"ok\":false,\"error\":\"out of memory\"}";
        sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, strlen(err));
        return;
    }
    char* wrBuf = (char*)wrGuard.ptr;
    size_t wrPos = 0;
    int64_t written = 0;
    int writeErr = 0;

    g_uploadActive.store(true);
    g_uploadBytes.store(0);
    g_uploadTotal.store(contentLen > 0 ? (uint64_t)contentLen : 0);
    pthread_mutex_lock(&g_stateMutex);
    snprintf(g_uploadName, sizeof(g_uploadName), "%s", fname);
    pthread_mutex_unlock(&g_stateMutex);

    auto flushBuf = [&]() -> bool {
        if (wrPos == 0) return true;
        size_t off = 0;
        while (off < wrPos) {
            ssize_t w = write(outFd, wrBuf + off, wrPos - off);
            if (w <= 0) { writeErr = errno; return false; }
            off += (size_t)w;
        }
        wrPos = 0;
        return true;
    };

    if (bodyStart) {
        ssize_t already = hdrRead - (bodyStart - reqHdr);
        if (already > 0) {
            size_t copyN = (size_t)already;
            if (copyN > WR_CAP) {
                write(outFd, bodyStart, copyN);
            } else {
                memcpy(wrBuf, bodyStart, copyN);
                wrPos = copyN;
            }
            written += already;
            g_uploadBytes.store((uint64_t)written);
        }
    }

    int zeroRetries = 0;
    while (!g_webStopReq.load() && (contentLen < 0 || written < contentLen)) {
        size_t space = WR_CAP - wrPos;
        if (space == 0) {
            if (!flushBuf()) break;
            space = WR_CAP;
        }
        if (contentLen >= 0) {
            int64_t remain = contentLen - written;
            if (remain <= 0) break;
            if ((int64_t)space > remain) space = (size_t)remain;
        }
        ssize_t n = recv(cfd, wrBuf + wrPos, space, 0);
        if (n > 0) {
            wrPos += (size_t)n;
            written += n;
            g_uploadBytes.store((uint64_t)written);
            zeroRetries = 0;
            if (wrPos >= WR_CAP && !flushBuf()) break;
        } else if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
            if (++zeroRetries > 120) break;
            sceKernelUsleep(2000);
        } else {
            break;
        }
    }
    if (writeErr == 0) flushBuf();
    g_uploadActive.store(false);
    if (writeErr != 0) {
        close(outFd);
        unlink(partPath);
        char err[160];
        int el = snprintf(err, sizeof(err), "{\"ok\":false,\"error\":\"write failed errno=%d (disk full?)\"}", writeErr);
        sendHttpResponse(cfd, "507 Insufficient Storage", "application/json", err, (size_t)el);
        return;
    }
    fsync(outFd);
    close(outFd);

    bool ok = (written > 0) && (contentLen <= 0 || written == contentLen);
    if (ok) {
        unlink(destPath);
        rename(partPath, destPath);
        char msg[160];
        snprintf(msg, sizeof(msg), "WEB UPLOAD: %s (%.1f MB)", fname, (double)written / (1024.0 * 1024.0));
        setToast(msg, false, 4500);
        setWebLastEvent( "UPLOADED %s", fname);
    } else {
        unlink(partPath);
        setToast("UPLOAD INCOMPLETE - REMOVED .PART", true, 4500);
    }

    char resp[360];
    int rlen = snprintf(resp, sizeof(resp), "{\"ok\":%s,\"path\":\"%s\",\"bytes\":%lld,\"expected\":%lld}",
        ok ? "true" : "false", destPath, (long long)written, (long long)contentLen);
    sendHttpResponse(cfd, ok ? "200 OK" : "400 Bad Request", "application/json", resp, (size_t)rlen);
}

struct NexoraDlArgs {
    char url[1024];
    char dest[512];
};

static void* nexoraDlWorkerThread(void* arg) {
    NexoraDlArgs* da = (NexoraDlArgs*)arg;
    uint64_t dlBytes = 0;
    const char* dlStage = "unknown";
    int dret = downloadUrlToFile(da->url, da->dest, &dlBytes, &dlStage);
    if (dret == 0) {
        setToast("DOWNLOAD COMPLETE - INSTALLING PKG...", false, 4500);
        int iret = installPkgFile(da->dest);
        if (iret == 0) setWebLastEvent("DL+INSTALL OK");
        else setWebLastEvent("INSTALL ERR 0X%08X", (unsigned int)iret);
    } else {
        char msg[180];
        snprintf(msg, sizeof(msg), "DL ERR [%s]: 0X%08X", dlStage, (unsigned int)dret);
        setToast(msg, true, 6500);
        setWebLastEvent("DL ERR %s", dlStage);
    }
    free(da);
    g_dlThreadBusy.store(false);
    return nullptr;
}

static void* nexoraQueueWorkerThread(void* arg) {
    (void)arg;
    int done = 0, failed = 0;
    while (!g_webStopReq.load()) {
        char qurl[1024] = "";
        pthread_mutex_lock(&g_stateMutex);
        if (g_dlQueueCount <= 0) {
            pthread_mutex_unlock(&g_stateMutex);
            break;
        }
        snprintf(qurl, sizeof(qurl), "%s", g_dlQueue[0]);
        for (int i = 1; i < g_dlQueueCount; i++) snprintf(g_dlQueue[i - 1], sizeof(g_dlQueue[0]), "%s", g_dlQueue[i]);
        g_dlQueueCount--;
        pthread_mutex_unlock(&g_stateMutex);

        const char* base = strrchr(qurl, '/');
        char fname[180] = "queued.pkg";
        if (base && base[1]) {
            snprintf(fname, sizeof(fname), "%s", base + 1);
            char* qm = strchr(fname, '?'); if (qm) *qm = '\0';
        }
        sanitizeUploadName(fname);
        if (!isPkgFileName(fname)) strncat(fname, ".pkg", sizeof(fname) - strlen(fname) - 1);
        mkdirRecursive(NEXORA_PKGS_DIR);
        char dest[512];
        snprintf(dest, sizeof(dest), "%s/%s", NEXORA_PKGS_DIR, fname);
        uint64_t b = 0; const char* st = "";
        if (downloadUrlToFile(qurl, dest, &b, &st) == 0) { installPkgFile(dest); done++; }
        else failed++;
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "QUEUE DONE: %d OK, %d FAILED", done, failed);
    setToast(msg, failed > 0, 5000);
    setWebLastEvent("Q DONE %d/%d", done, failed);
    g_dlThreadBusy.store(false);
    return nullptr;
}

static void handleWebClient(int cfd) {
    // Blocking client socket with 30s timeout inside its own worker thread (UI never blocks!)
    int fl = fcntl(cfd, F_GETFL, 0);
    if (fl >= 0) fcntl(cfd, F_SETFL, fl & ~O_NONBLOCK);
    struct timeval tv;
    tv.tv_sec = 30; tv.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct timeval tvS;
    tvS.tv_sec = 15; tvS.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tvS, sizeof(tvS));
    int rcvBuf = 2 * 1024 * 1024;
    setsockopt(cfd, SOL_SOCKET, SO_RCVBUF, &rcvBuf, sizeof(rcvBuf));

    NexoraBufGuard reqGuard(16384);
    if (!reqGuard.ptr) { close(cfd); return; }
    char* req = (char*)reqGuard.ptr;
    ssize_t n = 0;
    const char* hdrEnd = nullptr;
    while (n < 16384 - 1) {
        ssize_t r = recv(cfd, req + n, 16384 - 1 - (size_t)n, 0);
        if (r <= 0) break;
        n += r;
        req[n] = '\0';
        hdrEnd = strstr(req, "\r\n\r\n");
        if (hdrEnd) break;
    }
    if (n <= 0) { close(cfd); return; }
    char method[12] = "", fullUrl[4096] = "";
    sscanf(req, "%11s %4095s", method, fullUrl);

    char path[256] = "", query[3072] = "";
    const char* qmark = strchr(fullUrl, '?');
    if (qmark) {
        size_t plen = (size_t)(qmark - fullUrl);
        if (plen >= sizeof(path)) plen = sizeof(path) - 1;
        memcpy(path, fullUrl, plen);
        path[plen] = '\0';
        snprintf(query, sizeof(query), "%s", qmark + 1);
    } else {
        snprintf(path, sizeof(path), "%s", fullUrl);
    }

    if (strcmp(method, "OPTIONS") == 0) {
        sendHttpResponse(cfd, "204 No Content", "text/plain", "", 0);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/upload") == 0) {
        char fname[256] = "upload.bin", tdir[512] = "";
        getQueryParam(query, "name", fname, sizeof(fname));
        getQueryParam(query, "dir", tdir, sizeof(tdir));
        const char* bodyStart = hdrEnd ? (hdrEnd + 4) : nullptr;
        handleWebUpload(cfd, req, n, bodyStart, fname, tdir[0] ? tdir : nullptr);
    } else if (strcmp(path, "/api/dpi") == 0) {
        // Forward a direct PKG URL to Remote Package Installer running on this PS4.
        char url[2048] = "";
        getQueryParam(query, "url", url, sizeof(url));
        bool validUrl = (strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0);
        // JSON string escaping is deliberately strict: reject control chars and quotes.
        for (const unsigned char* p = (const unsigned char*)url; validUrl && *p; ++p) {
            if (*p < 0x20 || *p == '"' || *p == '\\') validUrl = false;
        }
        if (!validUrl) {
            const char* err = "{\"ok\":false,\"error\":\"Enter a valid direct HTTP/HTTPS PKG URL (max 2047 characters)\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            int sfd = socket(AF_INET, SOCK_STREAM, 0);
            if (sfd < 0) {
                const char* err = "{\"ok\":false,\"error\":\"Could not create connection socket\"}";
                sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, strlen(err));
            } else {
                struct sockaddr_in rpiAddr;
                memset(&rpiAddr, 0, sizeof(rpiAddr));
                rpiAddr.sin_family = AF_INET;
                rpiAddr.sin_port = htons(12800);
                rpiAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                if (nexoraConnectWithTimeout(sfd, (struct sockaddr*)&rpiAddr, sizeof(rpiAddr), 4) != 0) {
                    close(sfd);
                    const char* err = "{\"ok\":false,\"stage\":\"connect\",\"error\":\"Remote Package Installer is not listening on 127.0.0.1:12800. Start RPI on the PS4 first.\"}";
                    sendHttpResponse(cfd, "502 Bad Gateway", "application/json", err, strlen(err));
                } else {
                    // RPI may spend time preparing the package task before returning its HTTP response.
                    struct timeval ioTimeout; ioTimeout.tv_sec = 45; ioTimeout.tv_usec = 0;
                    setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &ioTimeout, sizeof(ioTimeout));
                    struct timeval sendTimeout; sendTimeout.tv_sec = 10; sendTimeout.tv_usec = 0;
                    setsockopt(sfd, SOL_SOCKET, SO_SNDTIMEO, &sendTimeout, sizeof(sendTimeout));
                    char body[2300], reqPkt[2800];
                    int bl = snprintf(body, sizeof(body), "{\"type\":\"direct\",\"packages\":[\"%s\"]}", url);
                    int rl = snprintf(reqPkt, sizeof(reqPkt),
                        "POST /api/install HTTP/1.1\r\nHost: 127.0.0.1:12800\r\nContent-Type: application/json\r\nAccept: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", bl, body);
                    bool packetOk = (bl > 0 && (size_t)bl < sizeof(body) && rl > 0 && (size_t)rl < sizeof(reqPkt));
                    size_t bytesSent = 0;
                    bool requestSent = packetOk && rpiSendAll(sfd, reqPkt, (size_t)rl, &bytesSent);
                    int sendErr = requestSent ? 0 : errno;
                    char rpiResp[8192]; memset(rpiResp, 0, sizeof(rpiResp));
                    int statusCode = 0, savedErr = 0;
                    bool responseComplete = requestSent && rpiReadHttpResponse(sfd, rpiResp, sizeof(rpiResp), &statusCode, &savedErr);
                    close(sfd);
                    if (!packetOk) {
                        const char* err = "{\"ok\":false,\"stage\":\"request\",\"error\":\"Could not prepare Remote Package Installer request\"}";
                        sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, strlen(err));
                    } else if (!requestSent && bytesSent == 0) {
                        char err[256];
                        snprintf(err, sizeof(err), "{\"ok\":false,\"stage\":\"send\",\"sent\":false,\"error\":\"Could not send request to RPI (socket error %d).\"}", sendErr);
                        sendHttpResponse(cfd, "502 Bad Gateway", "application/json", err, strlen(err));
                    } else if (!responseComplete) {
                        char err[512];
                        if (savedErr == EAGAIN || savedErr == EWOULDBLOCK) {
                            snprintf(err, sizeof(err), "{\"ok\":false,\"stage\":\"response\",\"sent\":true,\"outcome\":\"unknown\",\"error\":\"RPI did not finish its response within 45 seconds (socket error %d). The request may already be queued. Check the RPI install queue before retrying.\"}", savedErr);
                        } else {
                            snprintf(err, sizeof(err), "{\"ok\":false,\"stage\":\"response\",\"sent\":true,\"outcome\":\"unknown\",\"error\":\"RPI closed the connection or returned an incomplete HTTP response (socket error %d). Check the RPI install queue before retrying.\"}", savedErr);
                        }
                        sendHttpResponse(cfd, "504 Gateway Timeout", "application/json", err, strlen(err));
                    } else {
                        if (statusCode >= 200 && statusCode < 300) {
                            const char* out = "{\"ok\":true,\"stage\":\"accepted\",\"message\":\"RPI returned a successful HTTP response. Check the RPI queue on PS4.\"}";
                            sendHttpResponse(cfd, "200 OK", "application/json", out, strlen(out));
                            setWebLastEvent("RPI DIRECT URL ACCEPTED");
                        } else {
                            char err[256];
                            snprintf(err, sizeof(err), "{\"ok\":false,\"stage\":\"rejected\",\"status\":%d,\"error\":\"Remote Package Installer returned HTTP %d. Verify the RPI API/version.\"}", statusCode, statusCode);
                            sendHttpResponse(cfd, "502 Bad Gateway", "application/json", err, strlen(err));
                        }
                    }
                }
            }
        }
    } else if (strcmp(path, "/api/download") == 0) {
        char url[2048] = "", fname[192] = "";
        getQueryParam(query, "url", url, sizeof(url));
        getQueryParam(query, "name", fname, sizeof(fname));
        if (!fname[0]) {
            const char* sl = strrchr(url, '/');
            if (sl && sl[1]) snprintf(fname, sizeof(fname), "%s", sl + 1);
            else strcpy(fname, "download.pkg");
            char* q = strchr(fname, '?'); if (q) *q = '\0';
        }
        sanitizeUploadName(fname);
        if (!isPkgFileName(fname)) strncat(fname, ".pkg", sizeof(fname) - strlen(fname) - 1);
        char dest[512];
        mkdirRecursive(NEXORA_PKGS_DIR);
        snprintf(dest, sizeof(dest), "%s/%s", NEXORA_PKGS_DIR, fname);
        if (!url[0] || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) {
            const char* err = "{\"ok\":false,\"error\":\"Invalid http/https URL\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else if (g_dlThreadBusy.exchange(true)) {
            const char* err = "{\"ok\":false,\"error\":\"Another download is already running\"}";
            sendHttpResponse(cfd, "409 Conflict", "application/json", err, strlen(err));
        } else {
            NexoraDlArgs* da = (NexoraDlArgs*)calloc(1, sizeof(NexoraDlArgs));
            if (!da) {
                g_dlThreadBusy.store(false);
                const char* err = "{\"ok\":false,\"error\":\"out of memory\"}";
                sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, strlen(err));
            } else {
                snprintf(da->url, sizeof(da->url), "%s", url);
                snprintf(da->dest, sizeof(da->dest), "%s", dest);
                pthread_t tid;
                if (pthread_create(&tid, nullptr, nexoraDlWorkerThread, da) == 0) {
                    pthread_detach(tid);
                    setToast("BACKGROUND DOWNLOAD STARTED", false, 3500);
                    char json[360];
                    int jl = snprintf(json, sizeof(json), "{\"ok\":true,\"started\":true,\"path\":\"%s\"}", dest);
                    sendHttpResponse(cfd, "202 Accepted", "application/json", json, (size_t)jl);
                } else {
                    free(da);
                    g_dlThreadBusy.store(false);
                    const char* err = "{\"ok\":false,\"error\":\"thread create failed\"}";
                    sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, strlen(err));
                }
            }
        }
    } else if (strcmp(path, "/api/status") == 0) {
        char lastEv[96], dlSt[96], dlNm[160], upNm[160];
        int qCnt = 0;
        pthread_mutex_lock(&g_stateMutex);
        snprintf(lastEv, sizeof(lastEv), "%s", g_webLastEvent);
        snprintf(dlSt, sizeof(dlSt), "%s", g_dlStage);
        snprintf(dlNm, sizeof(dlNm), "%s", g_dlName);
        snprintf(upNm, sizeof(upNm), "%s", g_uploadName);
        qCnt = g_dlQueueCount;
        pthread_mutex_unlock(&g_stateMutex);
        char json[1024];
        int jlen = snprintf(json, sizeof(json),
            "{\"ver\":\"%s\",\"fw\":\"%s\",\"cpu\":%d,\"soc\":%d,\"fan\":%d,\"hdd_free\":%llu,\"hdd_total\":%llu,\"usb_free\":%llu,\"usb_total\":%llu,\"games\":%d,\"ip\":\"%s\",\"last\":\"%s\",\"dl_active\":%s,\"dl_bytes\":%llu,\"dl_total\":%llu,\"dl_stage\":\"%s\",\"dl_name\":\"%s\",\"dl_speed\":%.2f,\"dl_eta\":%d,\"dl_resumed\":%s,\"q_count\":%d,\"up_active\":%s,\"up_bytes\":%llu,\"up_total\":%llu,\"up_name\":\"%s\"}",
            APP_VERSION_STR, g_fwVersion, g_cpuTempC, g_socTempC, g_fanTargetC,
            (unsigned long long)g_hddFreeGB, (unsigned long long)g_hddTotalGB,
            (unsigned long long)g_usbFreeGB, (unsigned long long)g_usbTotalGB,
            g_gameCount, g_ps4IpStr, lastEv,
            g_dlActive.load() ? "true" : "false",
            (unsigned long long)g_dlBytes.load(), (unsigned long long)g_dlTotal.load(),
            dlSt, dlNm, getDlSpeed(), g_dlEtaSec.load(),
            g_dlResumed.load() ? "true" : "false", qCnt,
            g_uploadActive.load() ? "true" : "false",
            (unsigned long long)g_uploadBytes.load(), (unsigned long long)g_uploadTotal.load(), upNm);
        sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jlen);
    } else if (strcmp(path, "/api/fan") == 0) {
        char tbuf[16] = "";
        int tempC = 79;
        if (getQueryParam(query, "temp", tbuf, sizeof(tbuf))) tempC = atoi(tbuf);
        bool ok = applyFanThreshold(tempC, true);
        char json[160];
        int jlen = snprintf(json, sizeof(json), "{\"ok\":%s,\"fan\":%d,\"ret\":%d}", ok ? "true" : "false", g_fanTargetC, g_fanLastRet);
        sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jlen);
    } else if (strcmp(path, "/api/saves") == 0) {
        NexoraBufGuard jg(8192);
        if (jg.ptr) {
            char* json = (char*)jg.ptr;
            size_t pos = 0; bool first = true;
            pos += (size_t)snprintf(json + pos, 8192 - pos, "[");
            appendSaveJsonDir(SAVE_BACKUP_INTERNAL, "HDD", json, 8192, &pos, &first);
            appendSaveJsonDir(SAVE_BACKUP_USB, "USB0", json, 8192, &pos, &first);
            pos += (size_t)snprintf(json + pos, 8192 - pos, "]");
            sendHttpResponse(cfd, "200 OK", "application/json", json, pos);
        }
    } else if (strcmp(path, "/api/pkgs") == 0) {
        NexoraBufGuard jg(8192);
        if (jg.ptr) {
            char* json = (char*)jg.ptr;
            size_t pos = 0; bool first = true;
            pos += (size_t)snprintf(json + pos, 8192 - pos, "[");
            appendPkgJsonDir(NEXORA_PKGS_DIR, json, 8192, &pos, &first);
            appendPkgJsonDir("/data", json, 8192, &pos, &first);
            appendPkgJsonDir("/mnt/usb0", json, 8192, &pos, &first);
            pos += (size_t)snprintf(json + pos, 8192 - pos, "]");
            sendHttpResponse(cfd, "200 OK", "application/json", json, pos);
        }
    } else if (strcmp(path, "/api/install") == 0) {
        char pkgPath[512] = "";
        if (getQueryParam(query, "path", pkgPath, sizeof(pkgPath)) && pkgPath[0] == '/') {
            int ret = installPkgFile(pkgPath);
            char json[200];
            int jlen = snprintf(json, sizeof(json), "{\"ok\":%s,\"ret\":%d,\"hex\":\"0x%08X\"}", ret == 0 ? "true" : "false", ret, (unsigned int)ret);
            sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jlen);
        } else {
            const char* err = "{\"ok\":false,\"error\":\"missing path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        }
    } else if (strcmp(path, "/api/pkg/sha256") == 0) {
        char pkgPath[512] = "";
        if (getQueryParam(query, "path", pkgPath, sizeof(pkgPath)) && pkgPath[0] == '/' && strstr(pkgPath, "..") == nullptr) {
            char hex[65] = ""; uint64_t fsz = 0;
            bool ok = computeFileSha256(pkgPath, hex, &fsz);
            char json[256];
            int jl = snprintf(json, sizeof(json), "{\"ok\":%s,\"sha256\":\"%s\",\"bytes\":%llu}", ok ? "true" : "false", ok ? hex : "", (unsigned long long)fsz);
            sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jl);
        } else {
            const char* err = "{\"ok\":false,\"error\":\"invalid path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        }
    } else if (strcmp(path, "/api/system/cleanup") == 0) {
        int removed = 0; uint64_t freed = 0;
        cleanupPartFilesInDir(NEXORA_PKGS_DIR, &removed, &freed);
        cleanupPartFilesInDir("/data/NEXORA/uploads", &removed, &freed);
        char json[160];
        int jl = snprintf(json, sizeof(json), "{\"ok\":true,\"removed\":%d,\"freed_mb\":%.2f}", removed, (double)freed / 1048576.0);
        sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jl);
    } else if (strcmp(path, "/api/update/check") == 0) {
        char latest[64] = "";
        bool ok = fetchOtaLatestTag(latest, sizeof(latest));
        char json[256];
        int jl = snprintf(json, sizeof(json), "{\"ok\":%s,\"current\":\"%s\",\"latest\":\"%s\"}", ok ? "true" : "false", APP_VERSION_STR, ok ? latest : "");
        sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jl);
    } else if (strcmp(path, "/api/queue/add") == 0) {
        char u[1024] = "";
        if (getQueryParam(query, "url", u, sizeof(u)) && (strncmp(u, "http://", 7) == 0 || strncmp(u, "https://", 8) == 0)) {
            int qNow = -1;
            pthread_mutex_lock(&g_stateMutex);
            if (g_dlQueueCount < MAX_DL_QUEUE) {
                snprintf(g_dlQueue[g_dlQueueCount++], sizeof(g_dlQueue[0]), "%s", u);
                qNow = g_dlQueueCount;
            }
            pthread_mutex_unlock(&g_stateMutex);
            if (qNow >= 0) {
                char json[120];
                int jl = snprintf(json, sizeof(json), "{\"ok\":true,\"count\":%d}", qNow);
                sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jl);
            } else {
                const char* err = "{\"ok\":false,\"error\":\"queue full\"}";
                sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
            }
        } else {
            const char* err = "{\"ok\":false,\"error\":\"invalid url\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        }
    } else if (strcmp(path, "/api/queue/list") == 0) {
        NexoraBufGuard jg(16384);
        if (jg.ptr) {
            char* json = (char*)jg.ptr;
            size_t pos = 0;
            pthread_mutex_lock(&g_stateMutex);
            pos += (size_t)snprintf(json + pos, 16384 - pos, "[");
            for (int i = 0; i < g_dlQueueCount && pos < 16384 - 1100; i++) {
                pos += (size_t)snprintf(json + pos, 16384 - pos, "%s\"%s\"", i == 0 ? "" : ",", g_dlQueue[i]);
            }
            pos += (size_t)snprintf(json + pos, 16384 - pos, "]");
            pthread_mutex_unlock(&g_stateMutex);
            sendHttpResponse(cfd, "200 OK", "application/json", json, pos);
        }
    } else if (strcmp(path, "/api/queue/clear") == 0) {
        pthread_mutex_lock(&g_stateMutex);
        g_dlQueueCount = 0;
        pthread_mutex_unlock(&g_stateMutex);
        const char* ok = "{\"ok\":true,\"count\":0}";
        sendHttpResponse(cfd, "200 OK", "application/json", ok, strlen(ok));
    } else if (strcmp(path, "/api/queue/run") == 0) {
        int qNow = 0;
        pthread_mutex_lock(&g_stateMutex);
        qNow = g_dlQueueCount;
        pthread_mutex_unlock(&g_stateMutex);
        if (qNow <= 0) {
            const char* ok = "{\"ok\":false,\"error\":\"Queue is empty\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", ok, strlen(ok));
        } else if (g_dlThreadBusy.exchange(true)) {
            const char* err = "{\"ok\":false,\"error\":\"A download is already running\"}";
            sendHttpResponse(cfd, "409 Conflict", "application/json", err, strlen(err));
        } else {
            pthread_t tid;
            if (pthread_create(&tid, nullptr, nexoraQueueWorkerThread, nullptr) == 0) {
                pthread_detach(tid);
                char json[120];
                int jl = snprintf(json, sizeof(json), "{\"ok\":true,\"started\":true,\"count\":%d}", qNow);
                sendHttpResponse(cfd, "202 Accepted", "application/json", json, (size_t)jl);
            } else {
                g_dlThreadBusy.store(false);
                const char* err = "{\"ok\":false,\"error\":\"thread create failed\"}";
                sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, strlen(err));
            }
        }
    } else if (strcmp(path, "/api/fs/list") == 0) {
        char reqPath[512] = "/data/NEXORA/pkgs", normPath[512];
        getQueryParam(query, "path", reqPath, sizeof(reqPath));
        nexoraNormalizePath(reqPath, normPath, sizeof(normPath));
        if (!nexoraSafeAbsPath(normPath)) {
            const char* err = "{\"ok\":false,\"error\":\"path not allowed (use /data or /mnt/usb0)\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            struct FsEnt { char name[160]; bool isDir; uint64_t bytes; };
            const int MAX_FS = 256;
            NexoraBufGuard eg(sizeof(FsEnt) * MAX_FS);
            NexoraBufGuard jg(49152);
            if (eg.ptr && jg.ptr) {
                FsEnt* list = (FsEnt*)eg.ptr;
                int count = 0;
                DIR* d = opendir(normPath);
                if (!d) {
                    const char* err = "{\"ok\":false,\"error\":\"cannot open directory\"}";
                    sendHttpResponse(cfd, "404 Not Found", "application/json", err, strlen(err));
                } else {
                    struct dirent* ent;
                    while ((ent = readdir(d)) != nullptr && count < MAX_FS) {
                        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                        char full[640];
                        snprintf(full, sizeof(full), "%s/%s", normPath, ent->d_name);
                        bool isD = (ent->d_type == DT_DIR) ? true : ((ent->d_type == DT_REG) ? false : dirExists(full));
                        uint64_t fsz = isD ? 0 : getFileSizeLseek(full);
                        snprintf(list[count].name, sizeof(list[count].name), "%s", ent->d_name);
                        list[count].isDir = isD;
                        list[count].bytes = fsz;
                        count++;
                    }
                    closedir(d);
                    // Sort: folders first, then case-insensitive name
                    for (int i = 0; i < count - 1; i++) {
                        for (int j = i + 1; j < count; j++) {
                            bool swap = false;
                            if (list[i].isDir != list[j].isDir) swap = (!list[i].isDir && list[j].isDir);
                            else if (icaseCmp(list[i].name, list[j].name) > 0) swap = true;
                            if (swap) { FsEnt tmp = list[i]; list[i] = list[j]; list[j] = tmp; }
                        }
                    }
                    char* json = (char*)jg.ptr;
                    size_t pos = 0;
                    pos += (size_t)snprintf(json + pos, 49152 - pos, "{\"ok\":true,\"path\":");
                    nexoraAppendJsonStr(json, 49152, &pos, normPath);
                    pos += (size_t)snprintf(json + pos, 49152 - pos, ",\"items\":[");
                    for (int i = 0; i < count && pos < 49152 - 512; i++) {
                        if (i > 0) json[pos++] = ',';
                        pos += (size_t)snprintf(json + pos, 49152 - pos, "{\"name\":");
                        nexoraAppendJsonStr(json, 49152, &pos, list[i].name);
                        char full[640];
                        snprintf(full, sizeof(full), "%s/%s", normPath, list[i].name);
                        pos += (size_t)snprintf(json + pos, 49152 - pos, ",\"path\":");
                        nexoraAppendJsonStr(json, 49152, &pos, full);
                        pos += (size_t)snprintf(json + pos, 49152 - pos, ",\"isDir\":%s,\"bytes\":%llu}",
                            list[i].isDir ? "true" : "false", (unsigned long long)list[i].bytes);
                    }
                    pos += (size_t)snprintf(json + pos, 49152 - pos, "]}");
                    sendHttpResponse(cfd, "200 OK", "application/json", json, pos);
                }
            }
        }
    } else if (strcmp(path, "/api/fs/download") == 0) {
        char reqPath[512] = "", normPath[512], inl[8] = "";
        getQueryParam(query, "path", reqPath, sizeof(reqPath));
        getQueryParam(query, "inline", inl, sizeof(inl));
        nexoraNormalizePath(reqPath, normPath, sizeof(normPath));
        if (!nexoraSafeAbsPath(normPath) || dirExists(normPath)) {
            const char* err = "{\"ok\":false,\"error\":\"invalid file path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            sendHttpFileStream(cfd, normPath, strcmp(inl, "1") == 0);
        }
    } else if (strcmp(path, "/api/fs/mkdir") == 0) {
        char reqPath[512] = "", normPath[512];
        getQueryParam(query, "path", reqPath, sizeof(reqPath));
        nexoraNormalizePath(reqPath, normPath, sizeof(normPath));
        if (!nexoraSafeAbsPath(normPath) || nexoraIsProtectedRoot(normPath)) {
            const char* err = "{\"ok\":false,\"error\":\"invalid folder path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            bool ok = mkdirRecursive(normPath);
            char json[120];
            int jl = snprintf(json, sizeof(json), "{\"ok\":%s}", ok ? "true" : "false");
            sendHttpResponse(cfd, ok ? "200 OK" : "500 Internal Server Error", "application/json", json, (size_t)jl);
        }
    } else if (strcmp(path, "/api/fs/rename") == 0) {
        char fromRaw[512] = "", toRaw[512] = "", fromP[512], toP[512];
        getQueryParam(query, "from", fromRaw, sizeof(fromRaw));
        getQueryParam(query, "to", toRaw, sizeof(toRaw));
        nexoraNormalizePath(fromRaw, fromP, sizeof(fromP));
        nexoraNormalizePath(toRaw, toP, sizeof(toP));
        if (!nexoraSafeAbsPath(fromP) || !nexoraSafeAbsPath(toP) || nexoraIsProtectedRoot(fromP)) {
            const char* err = "{\"ok\":false,\"error\":\"invalid rename path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            bool ok = (rename(fromP, toP) == 0);
            char json[120];
            int jl = snprintf(json, sizeof(json), "{\"ok\":%s}", ok ? "true" : "false");
            sendHttpResponse(cfd, ok ? "200 OK" : "500 Internal Server Error", "application/json", json, (size_t)jl);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/fs/write") == 0) {
        char reqPath[512] = "", normPath[512];
        getQueryParam(query, "path", reqPath, sizeof(reqPath));
        nexoraNormalizePath(reqPath, normPath, sizeof(normPath));
        if (!nexoraSafeAbsPath(normPath) || nexoraIsProtectedRoot(normPath) || dirExists(normPath)) {
            const char* err = "{\"ok\":false,\"error\":\"invalid file path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            int64_t contentLen = -1;
            for (const char* p = req; *p; p++) {
                if ((p == req || p[-1] == '\n') &&
                    (strncmp(p, "Content-Length:", 15) == 0 || strncmp(p, "content-length:", 15) == 0)) {
                    contentLen = strtoll(p + 15, nullptr, 10);
                    break;
                }
            }
            const int64_t MAX_TXT = 512 * 1024;
            if (contentLen > MAX_TXT) {
                const char* err = "{\"ok\":false,\"error\":\"text file too large (max 512 KB)\"}";
                sendHttpResponse(cfd, "413 Payload Too Large", "application/json", err, strlen(err));
            } else {
                const char* bodyStart = hdrEnd ? (hdrEnd + 4) : nullptr;
                int outFd = open(normPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                if (outFd < 0) {
                    const char* err = "{\"ok\":false,\"error\":\"cannot write file\"}";
                    sendHttpResponse(cfd, "500 Internal Server Error", "application/json", err, strlen(err));
                } else {
                    int64_t written = 0;
                    if (bodyStart) {
                        ssize_t alr = n - (bodyStart - req);
                        if (alr > 0) {
                            if (alr > MAX_TXT) alr = MAX_TXT;
                            ssize_t w = write(outFd, bodyStart, (size_t)alr);
                            if (w > 0) written += w;
                        }
                    }
                    NexoraBufGuard tg(32768);
                    while (tg.ptr && written < MAX_TXT && (contentLen < 0 || written < contentLen)) {
                        size_t want = 32768;
                        if (contentLen >= 0 && (contentLen - written) < (int64_t)want) want = (size_t)(contentLen - written);
                        ssize_t r = recv(cfd, tg.ptr, want, 0);
                        if (r <= 0) break;
                        size_t off = 0;
                        while (off < (size_t)r) {
                            ssize_t w = write(outFd, tg.ptr + off, (size_t)r - off);
                            if (w <= 0) { written = -1; break; }
                            off += (size_t)w;
                        }
                        if (written < 0) break;
                        written += r;
                    }
                    fsync(outFd);
                    close(outFd);
                    bool ok = (written >= 0);
                    char json[160];
                    int jl = snprintf(json, sizeof(json), "{\"ok\":%s,\"bytes\":%lld}", ok ? "true" : "false", (long long)(ok ? written : 0));
                    sendHttpResponse(cfd, ok ? "200 OK" : "500 Internal Server Error", "application/json", json, (size_t)jl);
                }
            }
        }
    } else if (strcmp(path, "/api/fs/delete") == 0) {
        char reqPath[512] = "", normPath[512];
        getQueryParam(query, "path", reqPath, sizeof(reqPath));
        nexoraNormalizePath(reqPath, normPath, sizeof(normPath));
        if (!nexoraSafeAbsPath(normPath) || nexoraIsProtectedRoot(normPath)) {
            const char* err = "{\"ok\":false,\"error\":\"protected or invalid path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            bool ok = false;
            if (dirExists(normPath)) { deleteDirRecursive(normPath, 0); ok = !dirExists(normPath); }
            else { ok = (unlink(normPath) == 0); }
            char json[120];
            int jl = snprintf(json, sizeof(json), "{\"ok\":%s}", ok ? "true" : "false");
            sendHttpResponse(cfd, ok ? "200 OK" : "500 Internal Server Error", "application/json", json, (size_t)jl);
        }
    } else if (strcmp(path, "/api/fs/copy") == 0) {
        char fromRaw[512] = "", toRaw[512] = "", fromP[512], toP[512];
        getQueryParam(query, "from", fromRaw, sizeof(fromRaw));
        getQueryParam(query, "to", toRaw, sizeof(toRaw));
        nexoraNormalizePath(fromRaw, fromP, sizeof(fromP));
        nexoraNormalizePath(toRaw, toP, sizeof(toP));
        if (!nexoraSafeAbsPath(fromP) || !nexoraSafeAbsPath(toP) || strcmp(fromP, toP) == 0) {
            const char* err = "{\"ok\":false,\"error\":\"invalid copy path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else if (dirExists(fromP)) {
            int fcnt = 0; uint64_t bcnt = 0;
            copyDirRecursive(fromP, toP, &fcnt, &bcnt, 0);
            char json[180];
            int jl = snprintf(json, sizeof(json), "{\"ok\":true,\"files\":%d,\"bytes\":%llu}", fcnt, (unsigned long long)bcnt);
            sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jl);
        } else {
            uint64_t bcnt = 0;
            bool ok = copyFileBinary(fromP, toP, &bcnt);
            char json[180];
            int jl = snprintf(json, sizeof(json), "{\"ok\":%s,\"bytes\":%llu}", ok ? "true" : "false", (unsigned long long)bcnt);
            sendHttpResponse(cfd, ok ? "200 OK" : "500 Internal Server Error", "application/json", json, (size_t)jl);
        }
    } else if (strcmp(path, "/api/fs/info") == 0) {
        char reqPath[512] = "", normPath[512];
        getQueryParam(query, "path", reqPath, sizeof(reqPath));
        nexoraNormalizePath(reqPath, normPath, sizeof(normPath));
        if (!nexoraSafeAbsPath(normPath)) {
            const char* err = "{\"ok\":false,\"error\":\"invalid path\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            bool isD = dirExists(normPath);
            int files = isD ? 0 : 1;
            uint64_t bytes = 0;
            if (isD) measureDirRecursive(normPath, &files, &bytes, 0);
            else bytes = getFileSizeLseek(normPath);
            char json[768]; size_t pos = 0;
            pos += (size_t)snprintf(json + pos, sizeof(json) - pos, "{\"ok\":true,\"path\":");
            nexoraAppendJsonStr(json, sizeof(json), &pos, normPath);
            pos += (size_t)snprintf(json + pos, sizeof(json) - pos, ",\"isDir\":%s,\"files\":%d,\"bytes\":%llu}",
                isD ? "true" : "false", files, (unsigned long long)bytes);
            sendHttpResponse(cfd, "200 OK", "application/json", json, pos);
        }
    } else if (strcmp(path, "/api/stream/info") == 0) {
        char json[1024]; size_t pos = 0;
        pos += (size_t)snprintf(json + pos, sizeof(json) - pos,
            "{\"ok\":true,\"ip\":\"%s\",\"fw\":\"%s\",\"user_id\":\"0x%08X\",\"rp_ports\":\"9295-9297\",\"platforms\":[\"YouTube\",\"Twitch\",\"TikTok\",\"Kick\",\"Facebook\"],\"users\":[",
            g_ps4IpStr, g_fwVersion, (unsigned int)g_userId);
        bool first = true;
        DIR* hd = opendir("/user/home");
        if (hd) {
            struct dirent* ent;
            while ((ent = readdir(hd)) != nullptr && pos < sizeof(json) - 64) {
                if (ent->d_name[0] == '.') continue;
                if (!first) json[pos++] = ',';
                nexoraAppendJsonStr(json, sizeof(json), &pos, ent->d_name);
                first = false;
            }
            closedir(hd);
        }
        pos += (size_t)snprintf(json + pos, sizeof(json) - pos, "]}");
        sendHttpResponse(cfd, "200 OK", "application/json", json, pos);
    } else if (strcmp(path, "/api/files/list") == 0) {
        char dkey[32] = "pkgs";
        getQueryParam(query, "dir", dkey, sizeof(dkey));
        const char* root = nexoraMapFileDir(dkey);
        if (!root) {
            const char* err = "{\"ok\":false,\"error\":\"bad dir\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            NexoraBufGuard jg(12288);
            if (jg.ptr) {
                char* json = (char*)jg.ptr;
                size_t pos = 0; bool first = true;
                pos += (size_t)snprintf(json + pos, 12288 - pos, "[");
                DIR* d = opendir(root);
                if (d) {
                    struct dirent* ent;
                    while ((ent = readdir(d)) != nullptr && pos < 12288 - 256) {
                        if (ent->d_name[0] == '.') continue;
                        char full[600]; snprintf(full, sizeof(full), "%s/%s", root, ent->d_name);
                        int fd = open(full, O_RDONLY); uint64_t fsz = 0;
                        if (fd >= 0) { off_t s = lseek(fd, 0, SEEK_END); if (s > 0) fsz = (uint64_t)s; close(fd); }
                        pos += (size_t)snprintf(json + pos, 12288 - pos, "%s{\"name\":\"%s\",\"mb\":%.2f}", first ? "" : ",", ent->d_name, (double)fsz / 1048576.0);
                        first = false;
                    }
                    closedir(d);
                }
                pos += (size_t)snprintf(json + pos, 12288 - pos, "]");
                sendHttpResponse(cfd, "200 OK", "application/json", json, pos);
            }
        }
    } else if (strcmp(path, "/api/files/delete") == 0) {
        char dkey[32] = "", fname[256] = "";
        getQueryParam(query, "dir", dkey, sizeof(dkey));
        getQueryParam(query, "name", fname, sizeof(fname));
        const char* root = nexoraMapFileDir(dkey);
        if (!root || !nexoraSafeFilename(fname)) {
            const char* err = "{\"ok\":false,\"error\":\"invalid target\"}";
            sendHttpResponse(cfd, "400 Bad Request", "application/json", err, strlen(err));
        } else {
            char full[600]; snprintf(full, sizeof(full), "%s/%s", root, fname);
            bool ok = (unlink(full) == 0);
            char json[120];
            int jl = snprintf(json, sizeof(json), "{\"ok\":%s}", ok ? "true" : "false");
            sendHttpResponse(cfd, "200 OK", "application/json", json, (size_t)jl);
        }
    } else {
        static const char* html =
            "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
            "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1,maximum-scale=1\">"
            "<title>NEXORA Web Studio v01.04</title>"
            "<style>"
            ":root{--bg:#070d19;--card:#0f192d;--brd:#233b63;--acc:#36d1ff;--ok:#3ff0a5;--warn:#ffd166;--err:#ff5c77;--txt:#eaf2ff;--mut:#8aa4cb}"
            "*{box-sizing:border-box}body{background:radial-gradient(circle at top,#102344,#070d19 60%);color:var(--txt);font-family:system-ui,-apple-system,sans-serif;margin:0;padding:12px;min-height:100vh}"
            ".hdr{display:flex;justify-content:space-between;align-items:center;padding:10px 4px 14px}"
            ".brand{font-weight:800;font-size:19px;letter-spacing:.6px;color:var(--acc)}.ver{font-size:11px;padding:3px 8px;border-radius:99px;background:#132a4c;border:1px solid var(--acc);color:var(--acc)}"
            ".card{background:var(--card);border:1px solid var(--brd);border-radius:14px;padding:14px;margin-bottom:12px;box-shadow:0 8px 24px rgba(0,0,0,.35)}"
            "h2{font-size:12px;letter-spacing:1px;color:var(--ok);margin:0 0 10px;text-transform:uppercase}"
            ".grid{display:grid;grid-template-columns:1fr 1fr;gap:8px}.stat{background:#091224;border:1px solid #1b2f52;border-radius:10px;padding:9px}"
            ".stat .k{font-size:10px;color:var(--mut);text-transform:uppercase}.stat .v{font-size:17px;font-weight:700;margin-top:2px}"
            ".barWrap{height:10px;background:#091224;border:1px solid #1f365e;border-radius:99px;overflow:hidden;margin-top:8px}"
            ".bar{height:100%;width:0%;background:linear-gradient(90deg,var(--acc),var(--ok));transition:width .18s ease}"
            ".barText{font-size:12px;color:var(--mut);margin-top:6px;display:flex;justify-content:space-between}"
            ".btns{display:flex;flex-wrap:wrap;gap:6px}"
            "button{flex:1;min-width:60px;background:#16294a;color:#fff;border:1px solid var(--acc);border-radius:9px;padding:10px;font-weight:700;font-size:13px}"
            "button.g{background:#0f2e2c;border-color:var(--ok);color:var(--ok)}button.r{background:#3a1622;border-color:var(--err);color:var(--err)}button.sm{flex:0;padding:6px 9px;font-size:11px;min-width:auto}button.active{background:var(--acc);color:#06101f}.chips{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:8px}.chip{padding:5px 10px;border-radius:99px;background:#132645;border:1px solid var(--brd);color:var(--txt);font-size:11px;font-weight:700;cursor:pointer}.chip.on{border-color:var(--acc);color:var(--acc);background:#0f2b4e}.fsBar{display:flex;gap:6px;align-items:center;margin-bottom:8px}.fsPath{flex:1;font-size:12px;background:#091224;border:1px solid #1b2f52;border-radius:8px;padding:7px 9px;color:var(--acc);overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.fsRow{display:flex;justify-content:space-between;align-items:center;border-top:1px solid #1a2d4e;padding:9px 0;gap:8px;font-size:13px}.fsName{display:flex;align-items:center;gap:8px;min-width:0;flex:1;cursor:pointer}.fsName b{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.fsActs{display:flex;gap:4px;flex-wrap:wrap;justify-content:flex-end}#imgModal{position:fixed;inset:0;background:rgba(0,0,0,.88);display:none;align-items:center;justify-content:center;flex-direction:column;z-index:99;padding:16px}#imgModal img{max-width:100%;max-height:78vh;border-radius:10px;border:1px solid var(--brd)}.fsFull{position:fixed!important;inset:0;z-index:80;margin:0!important;border-radius:0!important;overflow-y:auto;padding:14px!important}.clipBar{display:none;align-items:center;justify-content:space-between;gap:6px;background:#132a4c;border:1px solid var(--acc);border-radius:9px;padding:7px 10px;margin-bottom:8px;font-size:12px}.fsChk{width:17px;height:17px;accent-color:var(--acc);flex:0 0 auto}.crumbs{display:flex;flex-wrap:wrap;align-items:center;gap:3px;flex:1;min-width:0}.crumb{font-size:11px;padding:3px 7px;border-radius:6px;background:#0d1c36;border:1px solid #203963;color:var(--acc);cursor:pointer}.crumb:hover{background:#16315e}.crumbSep{color:var(--mut);font-size:11px}.fsSummary{display:flex;justify-content:space-between;align-items:center;font-size:11px;color:var(--mut);padding:5px 2px 7px;border-bottom:1px solid #1a2d4e;margin-bottom:2px}.fsDrop{outline:2px dashed var(--acc);outline-offset:-4px;background:#0e2242!important}#txtModal{position:fixed;inset:0;background:rgba(4,9,18,.94);display:none;align-items:center;justify-content:center;flex-direction:column;z-index:99;padding:14px}#txtArea{width:100%;max-width:760px;height:68vh;background:#091224;color:#eaf2ff;border:1px solid var(--brd);border-radius:10px;padding:10px;font-family:monospace;font-size:13px;resize:none;line-height:1.45}"
            "input[type=url],input[type=file]{width:100%;padding:10px;border-radius:9px;border:1px solid var(--brd);background:#091224;color:#fff;margin-bottom:8px;font-size:13px}"
            ".item{display:flex;justify-content:space-between;align-items:center;border-top:1px solid #1a2d4e;padding:9px 0;gap:8px;font-size:13px}"
            ".item .meta{font-size:11px;color:var(--mut)}.badge{font-size:10px;padding:2px 6px;border-radius:6px;background:#172d50;color:var(--acc)}"
            "#toast{position:sticky;top:8px;z-index:9;display:none;background:#132642;border:1px solid var(--warn);color:var(--warn);padding:10px 12px;border-radius:10px;font-size:13px;font-weight:600;margin-bottom:10px}"
            "/* NEXORA responsive redesign */"
            "body{padding:clamp(14px,3vw,34px);font-size:16px}body> .hdr,body> #toast,body> .card{width:min(100%,1180px);margin-left:auto;margin-right:auto}"
            ".hdr{padding:18px 4px 24px}.brand{font-size:clamp(23px,3vw,34px);letter-spacing:1px}.ver{font-size:13px;padding:6px 12px}"
            ".card{padding:clamp(18px,2.5vw,28px);border-radius:20px;margin-bottom:18px;box-shadow:0 12px 34px rgba(0,0,0,.28)}"
            "h2{font-size:clamp(14px,1.6vw,18px);letter-spacing:1.2px;margin-bottom:16px}"
            ".grid{gap:12px}.stat{padding:15px;border-radius:14px}.stat .k{font-size:12px}.stat .v{font-size:clamp(20px,2.2vw,27px)}"
            "button{min-height:46px;padding:13px 16px;border-radius:12px;font-size:14px;cursor:pointer;transition:transform .12s,filter .12s}button:active{transform:scale(.98)}button:disabled{opacity:.55;cursor:wait}"
            "input,select,textarea{font:inherit;min-height:48px;border-radius:12px;padding:13px 15px}input[type=url]{width:100%;margin:4px 0 12px;background:#091224;color:var(--txt);border:1px solid var(--brd);outline:none}input:focus,textarea:focus{border-color:var(--acc);box-shadow:0 0 0 3px rgba(54,209,255,.12)}"
            ".btns{gap:10px}.barWrap{height:13px;margin-top:14px}.barText{font-size:13px;margin-top:8px}#toast{padding:14px 16px;border-radius:13px;font-size:14px;line-height:1.55}"
            ".item{padding:13px 0;gap:12px}.fsRow{padding:13px 0;font-size:14px}.fsPath{font-size:13px;padding:10px 12px}"
            "@media(min-width:900px){body{padding:28px 34px}.card{margin-bottom:20px}.grid{grid-template-columns:repeat(4,minmax(0,1fr))}.btns button{min-height:50px}}"
            "@media(max-width:520px){body{padding:10px}.hdr{padding:12px 2px 16px}.card{padding:15px;margin-bottom:12px;border-radius:16px}.grid{gap:8px}.stat{padding:11px}.btns button{flex:1 1 100%;min-height:46px}h2{font-size:13px}.brand{font-size:20px}}"
            "</style></head><body>"
            "<div class=hdr><div class=brand>NEXORA WEB STUDIO</div><div style=\"display:flex;align-items:center;gap:8px\"><button id=langBtn style=\"flex:0;padding:4px 10px;font-size:11px\" onclick=toggleLang()>AR/EN</button><span class=ver>v01.04</span></div></div>"
            "<div id=toast></div>"

            "<div class=card><h2>Live Console Monitor</h2><div class=grid>"
            "<div class=stat><div class=k>Firmware</div><div class=v id=v_fw>--</div></div>"
            "<div class=stat><div class=k>Games</div><div class=v id=v_games>--</div></div>"
            "<div class=stat><div class=k>CPU Temp</div><div class=v id=v_cpu>--</div></div>"
            "<div class=stat><div class=k>SoC Temp</div><div class=v id=v_soc>--</div></div></div>"
            "<div class=barText><span>Internal HDD Free</span><span id=v_hdd>--</span></div>"
            "<div class=barWrap><div class=bar id=b_hdd></div></div>"
            "<div class=barText><span>USB0</span><span id=v_usb>--</span></div></div>"

            "<div class=card><h2>Direct PKG URL Download</h2>"
            "<input type=url id=u placeholder=\"https://example.com/homebrew.pkg\">"
            "<div class=btns><button class=g onclick=dpi()>INSTALL DIRECTLY ON PS4 (RPI)</button><button onclick=dl()>DOWNLOAD TO PS4 STORAGE</button></div>"
            "<div class=barWrap><div class=bar id=b_dl></div></div>"
            "<div class=barText><span id=t_dl_stage>Idle</span><span id=t_dl_pct>0%</span></div></div>"

            "<div class=card><h2>Upload File to PS4 (Real Progress)</h2>"
            "<input type=file id=f>"
            "<button class=g style=width:100% onclick=up()>UPLOAD (200GB OK &middot; /data/NEXORA/)</button>"
            "<div class=barWrap><div class=bar id=b_up></div></div>"
            "<div class=barText><span id=t_up_stage>Ready</span><span id=t_up_pct>0%</span></div></div>"

            "<div class=card><h2>Fan Control (/dev/icc_fan)</h2><div class=btns id=fanBtns>"
            "<button data-t=60 onclick=setFan(60)>60&deg;C</button>"
            "<button data-t=65 onclick=setFan(65)>65&deg;C</button>"
            "<button data-t=70 onclick=setFan(70)>70&deg;C</button>"
            "<button data-t=75 onclick=setFan(75)>75&deg;C</button>"
            "<button data-t=79 class=g onclick=setFan(79)>79&deg;C</button></div></div>"

            "<div class=card><h2>System Tools &amp; Queue (v01.04)</h2><div class=btns><button onclick=addQ()>+ QUEUE URL</button><button class=g onclick=runQ()>RUN QUEUE (<span id=qc>0</span>)</button><button onclick=clearQ()>CLEAR Q</button></div><div class=btns style=margin-top:8px><button onclick=cleanTemp()>CLEAN .PART</button><button onclick=checkOta()>CHECK UPDATE</button></div></div>"

            "<div class=card id=fsCard><div style=display:flex;justify-content:space-between;align-items:center;margin-bottom:8px><h2 id=fsTitle style=margin:0>Full File Manager (/data &amp; USB0)</h2><div style=display:flex;gap:5px><button class=sm onclick=fsToggleSort() id=fsSortBtn>SORT: NAME</button><button class=sm onclick=fsToggleFull() id=fsFullBtn>&#9974;</button></div></div>"
            "<div class=chips>"
            "<span class=chip onclick=fsGo('/data/NEXORA/pkgs')>PKGS</span>"
            "<span class=chip onclick=fsGo('/data/NEXORA/uploads')>UPLOADS</span>"
            "<span class=chip onclick=fsGo('/data/NEXORA/saves')>SAVES</span>"
            "<span class=chip onclick=fsGo('/data/NEXORA/icons')>ICONS</span>"
            "<span class=chip onclick=fsGo('/data/NEXORA/pics')>PICS</span>"
            "<span class=chip onclick=fsGo('/data/NEXORA')>NEXORA</span>"
            "<span class=chip onclick=fsGo('/data')>/data</span>"
            "<span class=chip onclick=fsGo('/mnt/usb0')>USB0</span></div>"
            "<div class=clipBar id=fsClipBar><span id=fsClipTxt></span><div style=display:flex;gap:4px><button class='sm g' onclick=fsPaste()>PASTE HERE</button><button class='sm r' onclick=fsClearClip()>&#10005;</button></div></div>"
            "<div class=clipBar id=fsSelBar><span id=fsSelTxt></span><div style=display:flex;gap:4px><button class=sm onclick=fsBulkClip('copy')>COPY</button><button class=sm onclick=fsBulkClip('move')>MOVE</button><button class='sm r' onclick=fsBulkDel()>DEL</button><button class=sm onclick=fsClearSel()>&#10005;</button></div></div>"
            "<div class=fsBar><button class=sm onclick=fsUp()>&#8593;</button><div class=crumbs id=fsCrumbs></div><button class=sm onclick=fsRefresh()>&#8635;</button><button class='sm g' onclick=fsMkdir()>+ DIR</button></div>"
            "<div class=fsBar><input type=search id=fsSearch style=margin:0;flex:1 placeholder=\"Search in folder...\" oninput=fsRender()>"
            "<label class='chip on' style=white-space:nowrap;padding:8px 10px>&#8679; UPLOAD<input type=file id=fsUpFile style=display:none onchange=fsUploadHere(this)></label></div>"
            "<div class=fsSummary><span id=fsCount>0 items</span><span id=fsSumSize>0 B</span></div>"
            "<div id=fsList class=meta>Loading...</div></div>"

            "<div class=card><h2>Live Stream to All Platforms (Mobile)</h2>"
            "<div class=grid style=margin-bottom:8px>"
            "<div class=stat><div class=k>PS4 Host IP</div><div class=v id=st_ip>--</div></div>"
            "<div class=stat><div class=k>Remote Play Ports</div><div class=v>9295-9297</div></div></div>"
            "<div class=btns style=margin-bottom:8px><button class=g onclick=copyStreamIp()>COPY PS4 IP</button><button onclick=loadStreamInfo()>REFRESH INFO</button></div>"
            "<div class=meta id=st_guide style=line-height:1.55>"
            "PS4 suspends .pkg apps during gameplay, so live streaming uses:<br>"
            "<b>1) Chiaki-ng / PXPlay (Android, Free):</b> Enable Remote Play on PS4, connect to the IP above (60 FPS video+audio), then go live on <b>YouTube, Twitch, TikTok, Kick, Facebook</b> from your phone (Prism Live / Streamlabs / TikTok Live).<br>"
            "<b>2) USB-C HDMI Capture Card:</b> Best zero-lag 1080p60 pro streaming to all platforms.</div></div>"
            "<div id=imgModal onclick=this.style.display='none'><img id=imgPrev><div id=imgCap style=color:#fff;margin-top:8px;font-size:12px></div></div>"
            "<div id=txtModal><div style='width:100%;max-width:760px;display:flex;justify-content:space-between;align-items:center;margin-bottom:8px;gap:8px'><b id=txtTitle style='color:var(--acc);font-size:13px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap'></b><div style=display:flex;gap:6px><button class='sm g' onclick=fsSaveText()>SAVE</button><button class='sm r' onclick=\"document.getElementById('txtModal').style.display='none'\">&#10005;</button></div></div><textarea id=txtArea spellcheck=false></textarea></div>"
            "<div class=card><h2>PKG Installer (/data &amp; /mnt/usb0)</h2>"
            "<button style=width:100%;margin-bottom:6px onclick=loadPkgs()>REFRESH PKG LIST</button>"
            "<div id=pkgs class=meta>Loading...</div></div>"

            "<div class=card><h2>Save Backups</h2>"
            "<button style=width:100%;margin-bottom:6px onclick=loadSaves()>REFRESH SAVES</button>"
            "<div id=saves class=meta>Loading...</div></div>"

            "<script>"
            "let LANG=(navigator.language||'en').toLowerCase().startsWith('ar')?'ar':'en';"
            "const TR={ar:{h:['مراقبة الجهاز الحية','تحميل رابط PKG مباشر','رفع ملف إلى PS4 (سرعة عالية)','التحكم بالمروحة (/dev/icc_fan)','أدوات النظام وقائمة الانتظار (v01.04)','مدير الملفات الكامل (/data و USB0)','بث شاشة PS4 لجميع المنصات (من الجوال)','مثبّت PKG (/data/NEXORA/pkgs)','نسخ التخزينات الاحتياطية'],dl:'تحميل وتثبيت على PS4',up:'رفع إلى PS4',rf:'تحديث القائمة',rs:'تحديث التخزينات'},en:{h:['Live Console Monitor','Direct PKG URL Download','Upload File to PS4 (Fast 1MB Buf)','Fan Control (/dev/icc_fan)','System Tools & Queue (v01.04)','Full File Manager (/data & USB0)','Live Stream to All Platforms (Mobile)','PKG Installer (/data & /mnt/usb0)','Save Backups'],dl:'DOWNLOAD & INSTALL TO PS4',up:'UPLOAD (200GB OK · /data/NEXORA/)',rf:'REFRESH PKG LIST',rs:'REFRESH SAVES'}};"
            "function applyLang(){const ar=LANG==='ar';document.documentElement.dir=ar?'rtl':'ltr';document.documentElement.lang=LANG;const t=TR[LANG];const hs=document.querySelectorAll('h2');hs.forEach((e,i)=>{if(t.h[i])e.textContent=t.h[i]});const bdl=document.querySelector('button[onclick=\"dl()\"]');if(bdl)bdl.textContent=t.dl;const bup=document.querySelector('button[onclick=\"up()\"]');if(bup)bup.textContent=t.up;const brf=document.querySelector('button[onclick=\"loadPkgs()\"]');if(brf)brf.textContent=t.rf;const brs=document.querySelector('button[onclick=\"loadSaves()\"]');if(brs)brs.textContent=t.rs;document.getElementById('langBtn').textContent=ar?'EN':'عربي';}"
            "function toggleLang(){LANG=LANG==='ar'?'en':'ar';applyLang();}"
            "applyLang();"
            "function toast(m,err){const e=document.getElementById('toast');e.style.display='block';e.style.borderColor=err?'#ff5c77':'#3ff0a5';e.style.color=err?'#ff5c77':'#3ff0a5';e.textContent=m;}"
            "async function stat(){try{const d=await (await fetch('/api/status')).json();"
            "document.getElementById('v_fw').textContent=d.fw;"
            "document.getElementById('v_games').textContent=d.games;"
            "document.getElementById('v_cpu').textContent=d.cpu>0?d.cpu+' C':'N/A';"
            "document.getElementById('v_soc').textContent=d.soc>0?d.soc+' C':'N/A';"
            "document.getElementById('v_hdd').textContent=d.hdd_total>0?(d.hdd_free+' / '+d.hdd_total+' GB'):'N/A';"
            "if(d.hdd_total>0){const used=Math.max(0,Math.min(100,((d.hdd_total-d.hdd_free)/d.hdd_total)*100));document.getElementById('b_hdd').style.width=used.toFixed(1)+'%';}"
            "document.getElementById('v_usb').textContent=d.usb_total>0?(d.usb_free+' / '+d.usb_total+' GB'):'Not mounted';"
            "document.querySelectorAll('#fanBtns button').forEach(b=>b.classList.toggle('active',Number(b.dataset.t)===d.fan));"
            "if(d.dl_active||d.dl_bytes>0){const pct=d.dl_total>0?Math.min(100,(d.dl_bytes/d.dl_total)*100):0;"
            "document.getElementById('b_dl').style.width=(d.dl_total>0?pct.toFixed(1):25)+'%';"
            "document.getElementById('qc').textContent=d.q_count||0;const sp=(d.dl_speed>0?(' · '+d.dl_speed.toFixed(1)+' MB/s'):'')+(d.dl_eta>0?(' · ETA '+d.dl_eta+'s'):'');document.getElementById('t_dl_stage').textContent=d.dl_stage+(d.dl_resumed?' (RESUME)':'')+' ('+(d.dl_bytes/1048576).toFixed(1)+' MB)'+sp;"
            "document.getElementById('t_dl_pct').textContent=d.dl_total>0?pct.toFixed(0)+'%':'...';}"
            "}catch(e){}}"
            "async function setFan(t){const d=await (await fetch('/api/fan?temp='+t)).json();toast(d.ok?'Fan threshold set to '+d.fan+' C':'Fan error: '+d.ret,!d.ok);stat();}"
            "async function dpi(){const u=document.getElementById('u').value.trim();if(!u){toast('Paste a direct .pkg URL first',true);return;}if(!/^https?:\\/\\//i.test(u)){toast('URL must start with http:// or https://',true);return;}const b=document.querySelector('button[onclick=\"dpi()\"]');if(b){b.disabled=true;b.textContent='CONNECTING TO RPI...';}const stage=document.getElementById('t_dl_stage');const bar=document.getElementById('b_dl');if(stage)stage.textContent='Connecting to PS4 Remote Package Installer...';if(bar)bar.style.width='12%';toast('Connecting to RPI on PS4 port 12800...');const ctl=new AbortController();const timer=setTimeout(()=>ctl.abort(),65000);try{const r=await fetch('/api/dpi?url='+encodeURIComponent(u),{signal:ctl.signal,cache:'no-store'});const raw=await r.text();let d={};try{d=JSON.parse(raw)}catch(_){d={ok:false,error:'Invalid response from PS4 web server'};}if(d.ok){if(bar)bar.style.width='100%';if(stage)stage.textContent='RPI accepted request · Check PS4 RPI queue';toast(d.message||'RPI accepted the request. Check its queue on PS4.',false);}else{if(stage)stage.textContent=d.outcome==='unknown'?'RPI result unknown · Check its queue before retrying':'Failed at '+(d.stage||'request');toast((d.error||('RPI request failed (HTTP '+r.status+')'))+(d.sent?' — request may have been accepted; check the RPI queue before retrying.':''),true);}}catch(e){if(stage)stage.textContent=e.name==='AbortError'?'RPI response timed out · Check queue before retrying':'Connection failed';toast(e.name==='AbortError'?'Timed out waiting for the web server. Check the RPI install queue on PS4 before retrying.':'RPI connection error: '+e.message,true);}finally{clearTimeout(timer);if(b){b.disabled=false;b.textContent='INSTALL DIRECTLY ON PS4 (RPI)';}}}"
            "async function dl(){const u=document.getElementById('u').value.trim();if(!u){toast('Paste a direct .pkg URL first',true);return;}"
            "document.getElementById('b_dl').style.width='10%';document.getElementById('t_dl_stage').textContent='Connecting...';toast('Downloading directly to PS4...');"
            "try{const d=await (await fetch('/api/download?url='+encodeURIComponent(u))).json();"
            "if(d.ok&&d.started){document.getElementById('t_dl_stage').textContent='Started in background...';toast('Download running in background (app stays responsive)');stat();}else if(d.ok){document.getElementById('b_dl').style.width='100%';document.getElementById('t_dl_pct').textContent='100%';document.getElementById('t_dl_stage').textContent='Install Started';toast('Downloaded & install started! Check PS4 notifications');loadPkgs();}"
            "else{document.getElementById('t_dl_stage').textContent='Failed: '+(d.stage||'')+' '+(d.hex||'');toast('Error ['+(d.stage||'err')+']: '+(d.hex||d.error),true);}}"
            "catch(e){toast('Connection error: '+e.message,true);}stat();}"
            "function up(){const f=document.getElementById('f').files[0];if(!f){toast('Choose a file first',true);return;}"
            "const xhr=new XMLHttpRequest();const t0=Date.now();"
            "xhr.open('POST','/api/upload?name='+encodeURIComponent(f.name),true);"
            "xhr.upload.onprogress=e=>{if(e.lengthComputable){const p=(e.loaded/e.total)*100;const sp=(e.loaded/1048576)/Math.max(0.1,(Date.now()-t0)/1000);"
            "document.getElementById('b_up').style.width=p.toFixed(1)+'%';document.getElementById('t_up_pct').textContent=p.toFixed(0)+'%';"
            "document.getElementById('t_up_stage').textContent=(e.loaded/1048576).toFixed(1)+' / '+(e.total/1048576).toFixed(1)+' MB ('+sp.toFixed(1)+' MB/s)';}};"
            "xhr.onload=()=>{try{const d=JSON.parse(xhr.responseText);"
            "if(d.ok){document.getElementById('b_up').style.width='100%';document.getElementById('t_up_pct').textContent='100%';document.getElementById('t_up_stage').textContent='Saved';toast('Uploaded: '+d.path);loadPkgs();}"
            "else toast('Upload failed: '+(d.error||d.bytes+'/'+d.expected),true);}catch(e){toast('Bad response from PS4',true);}};"
            "xhr.onerror=()=>toast('Upload network error (check Wi-Fi / file size)',true);"
            "toast('Uploading '+f.name+'...');xhr.send(f);}"
            "async function loadPkgs(){try{const l=await (await fetch('/api/pkgs')).json();"
            "document.getElementById('pkgs').innerHTML=l.length?l.map(p=>`<div class=item><div><b>${p.name}</b><div class=meta>${p.mb} MB &middot; <span class=badge>${p.path.startsWith('/mnt/usb0')?'USB0':'HDD'}</span></div></div><div style=display:flex;gap:6px><button style=flex:0;padding:8px 10px onclick=\"sha('${encodeURIComponent(p.path)}')\">SHA</button><button class=g style=flex:0;padding:8px 12px onclick=\"inst('${encodeURIComponent(p.path)}')\">INSTALL</button></div></div>`).join(''):'No .pkg files found';}catch(e){}}"
            "async function sha(p){toast('Calculating SHA-256...');const d=await (await fetch('/api/pkg/sha256?path='+p)).json();toast(d.ok?'SHA-256: '+d.sha256:'SHA error',!d.ok);}async function cleanTemp(){const d=await (await fetch('/api/system/cleanup')).json();toast('Cleaned '+d.removed+' .part files ('+d.freed_mb+' MB freed)');stat();}async function checkOta(){toast('Checking GitHub releases...');const d=await (await fetch('/api/update/check')).json();toast(d.ok?('Current: '+d.current+' | Latest: '+d.latest):'No release tag found or offline',!d.ok);}async function addQ(){const u=document.getElementById('u').value.trim();if(!u){toast('Paste URL first',true);return;}const d=await (await fetch('/api/queue/add?url='+encodeURIComponent(u))).json();toast(d.ok?'Queued! Total: '+d.count:d.error,!d.ok);stat();}async function clearQ(){await fetch('/api/queue/clear');toast('Queue cleared');stat();}async function runQ(){const d=await (await fetch('/api/queue/run')).json();toast(d.started?('Queue started in background ('+d.count+' items)'):(d.error||'Queue error'),!d.ok);stat();}async function loadFiles(){const l=await (await fetch('/api/files/list?dir=pkgs')).json();document.getElementById('filesBox').innerHTML=l.length?l.map(f=>`<div class=item><span>${f.name} (${f.mb} MB)</span><button style=flex:0;padding:4px 8px;background:#3a1622;color:#ff5c77 onclick=\"delF('pkgs','${encodeURIComponent(f.name)}')\">DEL</button></div>`).join(''):'Empty';}async function delF(dir,n){if(!confirm('Delete '+decodeURIComponent(n)+'?'))return;const d=await (await fetch('/api/files/delete?dir='+dir+'&name='+n)).json();toast(d.ok?'Deleted':'Delete failed',!d.ok);loadFiles();loadPkgs();stat();}async function inst(p){toast('Starting install...');const d=await (await fetch('/api/install?path='+p)).json();toast(d.ok?'Install started! Check PS4 notifications':'Install failed: '+d.hex,!d.ok);}"
            "async function loadSaves(){try{const l=await (await fetch('/api/saves')).json();"
            "document.getElementById('saves').innerHTML=l.length?l.map(s=>`<div class=item><div><b>${s.id}</b><div class=meta>${s.files} files &middot; ${s.mb} MB</div></div><span class=badge>${s.loc}</span></div>`).join(''):'No backups yet';}catch(e){}}"
            "let FS_CUR='/data/NEXORA/pkgs',FS_ITEMS=[],FS_SORT='name',FS_SEL=new Set(),FS_CLIP=null;"
    "function fmtSz(b){if(!b)return '0 B';if(b>=1073741824)return (b/1073741824).toFixed(2)+' GB';if(b>=1048576)return (b/1048576).toFixed(1)+' MB';return Math.ceil(b/1024)+' KB';}"
    "function fsToggleFull(){const c=document.getElementById('fsCard');c.classList.toggle('fsFull');document.getElementById('fsFullBtn').textContent=c.classList.contains('fsFull')?'✕':'⛶';}"
    "function fsToggleSort(){FS_SORT=FS_SORT==='name'?'size':(FS_SORT==='size'?'type':'name');document.getElementById('fsSortBtn').textContent='SORT: '+FS_SORT.toUpperCase();fsRender();}"
    "function fsUpdateBars(){const cb=document.getElementById('fsClipBar');if(FS_CLIP&&FS_CLIP.items.length){cb.style.display='flex';document.getElementById('fsClipTxt').textContent=FS_CLIP.mode.toUpperCase()+': '+FS_CLIP.items.length+' item(s)';}else cb.style.display='none';"
    "const sb=document.getElementById('fsSelBar');if(FS_SEL.size){sb.style.display='flex';document.getElementById('fsSelTxt').textContent=FS_SEL.size+(LANG==='ar'?' محدد':' selected');}else sb.style.display='none';}"
    "function fsToggleSel(p,chk){if(chk)FS_SEL.add(p);else FS_SEL.delete(p);fsUpdateBars();}"
    "function fsClearSel(){FS_SEL.clear();fsUpdateBars();fsRender();}"
    "function fsClearClip(){FS_CLIP=null;fsUpdateBars();}"
    "function fsSetClip(mode,paths){FS_CLIP={mode,items:paths.slice()};FS_SEL.clear();fsUpdateBars();fsRender();toast(mode.toUpperCase()+': '+paths.length+' item(s). Open target folder & tap PASTE.');}"
    "function fsBulkClip(mode){if(FS_SEL.size)fsSetClip(mode,Array.from(FS_SEL));}"
    "async function fsPaste(){if(!FS_CLIP||!FS_CLIP.items.length)return;toast('Processing...');let ok=0,fail=0;"
    "for(const src of FS_CLIP.items){const name=src.split('/').pop();const dst=FS_CUR+'/'+name;"
    "const ep=FS_CLIP.mode==='move'?('/api/fs/rename?from='+encodeURIComponent(src)+'&to='+encodeURIComponent(dst)):('/api/fs/copy?from='+encodeURIComponent(src)+'&to='+encodeURIComponent(dst));"
    "const d=await (await fetch(ep)).json();if(d.ok)ok++;else fail++;}"
    "if(FS_CLIP.mode==='move')FS_CLIP=null;fsUpdateBars();toast('Done: '+ok+' ok, '+fail+' failed',fail>0);fsRefresh();loadPkgs();}"
    "async function fsBulkDel(){if(!FS_SEL.size)return;if(!confirm((LANG==='ar'?'حذف العناصر المحددة (':'Delete selected (')+FS_SEL.size+')?'))return;let ok=0,fail=0;"
    "for(const p of Array.from(FS_SEL)){const d=await (await fetch('/api/fs/delete?path='+encodeURIComponent(p))).json();if(d.ok)ok++;else fail++;}"
    "FS_SEL.clear();fsUpdateBars();toast('Deleted: '+ok+', failed: '+fail,fail>0);fsRefresh();loadPkgs();stat();}"
    "async function fsGo(p){FS_CUR=p;FS_SEL.clear();fsUpdateBars();await fsRefresh();}"
    "function fsRenderCrumbs(){const el=document.getElementById('fsCrumbs');if(!el)return;const parts=FS_CUR.split('/').filter(Boolean);let acc='';el.innerHTML=parts.map((p,i)=>{acc+='/'+p;const target=encodeURIComponent(acc);return (i?'<span class=crumbSep>/</span>':'')+`<span class=crumb onclick=\"fsGo(decodeURIComponent('${target}'))\">${p}</span>`;}).join('');}"
    "let FS_REQ_ID=0;async function fsRefresh(){const reqId=++FS_REQ_ID;const list=document.getElementById('fsList');if(!list)return;fsRenderCrumbs();list.textContent=(LANG==='ar'?'جاري تحميل الملفات...':'Loading files...');"
    "document.querySelectorAll('.chips .chip').forEach(c=>c.classList.remove('on'));"
    "try{const ctl=new AbortController();const timer=setTimeout(()=>ctl.abort(),12000);let response;try{response=await fetch('/api/fs/list?path='+encodeURIComponent(FS_CUR),{cache:'no-store',signal:ctl.signal});}finally{clearTimeout(timer);}"
    "if(!response.ok)throw new Error('HTTP '+response.status);const d=await response.json();if(reqId!==FS_REQ_ID)return;"
    "if(!d||!d.ok){FS_ITEMS=[];list.textContent=(d&&d.error)?d.error:(LANG==='ar'?'تعذر قراءة المجلد':'Could not read folder');return;}"
    "if(d.path)FS_CUR=d.path;FS_ITEMS=Array.isArray(d.items)?d.items:[];fsRender();}catch(e){if(reqId!==FS_REQ_ID)return;FS_ITEMS=[];list.textContent=(e&&e.name==='AbortError')?(LANG==='ar'?'انتهت مهلة الاتصال بالسيرفر':'Server timed out after 12 seconds'):(LANG==='ar'?'فشل الاتصال بالسيرفر: ':'Server connection failed: ')+(e.message||'Unknown error');}}"
    "function fsUp(){if(FS_CUR==='/data'||FS_CUR==='/mnt/usb0')return;const i=FS_CUR.lastIndexOf('/');if(i>0)fsGo(FS_CUR.slice(0,i));}"
    "function fsRender(){const q=(document.getElementById('fsSearch').value||'').toLowerCase();"
    "const arr=FS_ITEMS.filter(x=>!q||x.name.toLowerCase().includes(q)).slice();"
    "arr.sort((a,b)=>{if(a.isDir!==b.isDir)return a.isDir?-1:1;if(FS_SORT==='size')return b.bytes-a.bytes;"
    "if(FS_SORT==='type'){const ea=(a.name.split('.').pop()||'').toLowerCase(),eb=(b.name.split('.').pop()||'').toLowerCase();if(ea!==eb)return ea.localeCompare(eb);}"
    "return a.name.toLowerCase().localeCompare(b.name.toLowerCase());});"
    "const totalB=arr.reduce((s,x)=>s+(x.bytes||0),0);const fc=document.getElementById('fsCount');if(fc)fc.textContent=arr.length+(LANG==='ar'?' عنصر':' items');const fss=document.getElementById('fsSumSize');if(fss)fss.textContent=fmtSz(totalB);"
    "if(!arr.length){document.getElementById('fsList').innerHTML='<div style=padding:10px;opacity:.7>'+(LANG==='ar'?'المجلد فارغ':'Empty folder')+'</div>';return;}"
    "document.getElementById('fsList').innerHTML=arr.map(x=>{const ep=encodeURIComponent(x.path);const low=x.name.toLowerCase();"
    "const isPkg=!x.isDir&&low.endsWith('.pkg');const isImg=!x.isDir&&/\\.(png|jpe?g|bmp)$/.test(low);const isTxt=!x.isDir&&/\\.(txt|log|cfg|json|ini|xml|md|csv)$/.test(low);"
    "const icon=x.isDir?'&#128193;':(isPkg?'&#128230;':(isImg?'&#128444;':(isTxt?'&#128221;':'&#128196;')));"
    "const openAct=x.isDir?`fsGo(decodeURIComponent('${ep}'))`:(isImg?`fsPreview('${ep}','${encodeURIComponent(x.name)}')`:(isTxt?`fsOpenText('${ep}','${encodeURIComponent(x.name)}')`:''));"
    "const chk=FS_SEL.has(x.path)?'checked':'';"
    "let acts='';"
    "if(isPkg)acts+=`<button class='sm g' onclick=\"inst('${ep}')\">${LANG==='ar'?'تثبيت':'INST'}</button><button class=sm onclick=\"sha('${ep}')\">SHA</button>`;"
    "if(isImg)acts+=`<button class='sm g' onclick=\"fsPreview('${ep}','${encodeURIComponent(x.name)}')\">${LANG==='ar'?'عرض':'VIEW'}</button>`;"
    "if(isTxt)acts+=`<button class='sm g' onclick=\"fsOpenText('${ep}','${encodeURIComponent(x.name)}')\">${LANG==='ar'?'تحرير':'EDIT'}</button>`;"
    "if(!x.isDir)acts+=`<a href='/api/fs/download?path=${ep}'><button class=sm>&#8595;</button></a>`;"
    "acts+=`<button class=sm onclick=\"fsInfo('${ep}')\">i</button>`;"
    "acts+=`<button class=sm onclick=\"fsSetClip('copy',[decodeURIComponent('${ep}')])\">&#10697;</button>`;"
    "acts+=`<button class=sm onclick=\"fsRename('${ep}','${encodeURIComponent(x.name)}')\">&#9998;</button>`;"
    "acts+=`<button class='sm r' onclick=\"fsDel('${ep}','${encodeURIComponent(x.name)}')\">&#128465;</button>`;"
    "return `<div class=fsRow><input type=checkbox class=fsChk ${chk} onchange=\"fsToggleSel(decodeURIComponent('${ep}'),this.checked)\"><div class=fsName onclick=\"${openAct}\"><span>${icon}</span><div><b>${x.name}</b><div class=meta>${x.isDir?(LANG==='ar'?'مجلد':'Folder'):fmtSz(x.bytes)}</div></div></div><div class=fsActs>${acts}</div></div>`;}).join('');}"
    "async function fsInfo(ep){const d=await (await fetch('/api/fs/info?path='+ep)).json();if(!d.ok){toast('Info error',true);return;}toast((d.isDir?('Folder · '+d.files+' files · '):'File · ')+fmtSz(d.bytes)+' · '+d.path);}"
    "function fsPreview(ep,en){document.getElementById('imgPrev').src='/api/fs/download?inline=1&path='+ep;document.getElementById('imgCap').textContent=decodeURIComponent(en);document.getElementById('imgModal').style.display='flex';}"
    "async function fsMkdir(){const n=prompt(LANG==='ar'?'اسم المجلد الجديد:':'New folder name:');if(!n)return;const np=FS_CUR+'/'+n.split('/').join('_');"
    "const d=await (await fetch('/api/fs/mkdir?path='+encodeURIComponent(np))).json();toast(d.ok?'Folder created':'Failed to create folder',!d.ok);fsRefresh();}"
    "async function fsRename(ep,en){const oldN=decodeURIComponent(en);const n=prompt(LANG==='ar'?'الاسم الجديد:':'New name:',oldN);if(!n||n===oldN)return;const np=FS_CUR+'/'+n.split('/').join('_');"
    "const d=await (await fetch('/api/fs/rename?from='+ep+'&to='+encodeURIComponent(np))).json();toast(d.ok?'Renamed':'Rename failed',!d.ok);fsRefresh();loadPkgs();}"
    "async function fsDel(ep,en){if(!confirm((LANG==='ar'?'حذف ':'Delete ')+decodeURIComponent(en)+'?'))return;"
    "const d=await (await fetch('/api/fs/delete?path='+ep)).json();toast(d.ok?'Deleted':'Delete failed',!d.ok);fsRefresh();loadPkgs();stat();}"
    "function fsUploadHere(inp){const f=inp.files[0];if(!f)return;const xhr=new XMLHttpRequest();const t0=Date.now();"
    "xhr.open('POST','/api/upload?name='+encodeURIComponent(f.name)+'&dir='+encodeURIComponent(FS_CUR),true);"
    "xhr.upload.onprogress=e=>{if(e.lengthComputable){const p=(e.loaded/e.total)*100;const sp=(e.loaded/1048576)/Math.max(0.1,(Date.now()-t0)/1000);"
    "document.getElementById('b_up').style.width=p.toFixed(1)+'%';document.getElementById('t_up_pct').textContent=p.toFixed(0)+'%';"
    "document.getElementById('t_up_stage').textContent=f.name+' · '+sp.toFixed(1)+' MB/s';}};"
    "xhr.onload=()=>{inp.value='';try{const d=JSON.parse(xhr.responseText);toast(d.ok?('Uploaded to '+FS_CUR):('Upload failed: '+(d.error||'')),!d.ok);fsRefresh();loadPkgs();}catch(e){toast('Bad response',true);}};"
    "xhr.onerror=()=>{inp.value='';toast('Upload error',true);};toast('Uploading to '+FS_CUR+'...');xhr.send(f);}"
    "let ST_IP='';async function loadStreamInfo(){try{const r=await fetch('/api/stream/info',{cache:'no-store'});if(!r.ok)throw new Error('HTTP '+r.status);const d=await r.json();if(d&&d.ok&&d.ip){ST_IP=d.ip;document.getElementById('st_ip').textContent=d.ip;}else{ST_IP='';document.getElementById('st_ip').textContent='N/A';}}catch(e){ST_IP='';const el=document.getElementById('st_ip');if(el)el.textContent='Unavailable';}}"
    "async function copyStreamIp(){if(!ST_IP)await loadStreamInfo();if(!ST_IP){toast(LANG==='ar'?'تعذر الحصول على عنوان PS4':'Could not get PS4 IP',true);return;}let copied=false;try{if(navigator.clipboard&&window.isSecureContext){await navigator.clipboard.writeText(ST_IP);copied=true;}}catch(e){}if(!copied){const t=document.createElement('textarea');t.value=ST_IP;t.setAttribute('readonly','');t.style.position='fixed';t.style.opacity='0';document.body.appendChild(t);t.select();try{copied=document.execCommand('copy');}catch(e){}document.body.removeChild(t);}toast(copied?((LANG==='ar'?'تم نسخ عنوان PS4: ':'Copied PS4 IP: ')+ST_IP):(LANG==='ar'?'انسخ العنوان يدوياً: ':'Copy this IP manually: ')+ST_IP,!copied);}"
    "let TXT_EP='';async function fsOpenText(ep,en){try{const r=await fetch('/api/fs/download?inline=1&path='+ep);if(!r.ok){toast('Cannot open file',true);return;}const t=await r.text();TXT_EP=ep;document.getElementById('txtTitle').textContent=decodeURIComponent(en);document.getElementById('txtArea').value=t;document.getElementById('txtModal').style.display='flex';}catch(e){toast('Read error',true);}}"
    "async function fsSaveText(){if(!TXT_EP)return;const body=document.getElementById('txtArea').value;const d=await (await fetch('/api/fs/write?path='+TXT_EP,{method:'POST',headers:{'Content-Type':'text/plain'},body})).json();toast(d.ok?'Saved!':('Save failed: '+(d.error||'')),!d.ok);if(d.ok){document.getElementById('txtModal').style.display='none';fsRefresh();}}"
    "(function(){const card=document.getElementById('fsCard');if(!card)return;['dragenter','dragover'].forEach(ev=>card.addEventListener(ev,e=>{e.preventDefault();card.classList.add('fsDrop');}));['dragleave','drop'].forEach(ev=>card.addEventListener(ev,e=>{e.preventDefault();card.classList.remove('fsDrop');}));card.addEventListener('drop',e=>{const f=e.dataTransfer&&e.dataTransfer.files&&e.dataTransfer.files[0];if(f)fsUploadHere({files:[f],value:''});});})();"
    "stat();loadPkgs();loadSaves();fsRefresh();loadStreamInfo();setInterval(stat,1000);"
            "</script></body></html>";
        sendHttpResponse(cfd, "200 OK", "text/html; charset=utf-8", html, strlen(html));
    }
    close(cfd);
}

struct NexoraClientArg { int cfd; };

static void* webClientThreadFunc(void* arg) {
    NexoraClientArg* ca = (NexoraClientArg*)arg;
    int cfd = ca->cfd;
    free(ca);
    handleWebClient(cfd);
    g_webClientCount.fetch_sub(1);
    return nullptr;
}

static void* webServerThreadFunc(void* arg) {
    (void)arg;
    while (!g_webStopReq.load()) {
        int lfd = g_webListenFd;
        if (lfd < 0) break;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(lfd, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 400000; // 400ms wake interval for clean shutdown
        int sel = select(lfd + 1, &rfds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;
        if (g_webStopReq.load()) break;
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int cfd = accept(lfd, (struct sockaddr*)&cli, &clen);
        if (cfd < 0) continue;
        if (g_webClientCount.load() >= 8) {
            close(cfd);
            continue;
        }
        NexoraClientArg* ca = (NexoraClientArg*)malloc(sizeof(NexoraClientArg));
        if (!ca) { close(cfd); continue; }
        ca->cfd = cfd;
        g_webClientCount.fetch_add(1);
        pthread_t tid;
        if (pthread_create(&tid, nullptr, webClientThreadFunc, ca) == 0) {
            pthread_detach(tid);
        } else {
            g_webClientCount.fetch_sub(1);
            free(ca);
            close(cfd);
        }
    }
    return nullptr;
}

static void loadSaveBackupsList() {
    g_saveCount = 0; g_saveIndex = 0; g_saveScroll = 0;
    const char* root = g_saveMgrUsb ? SAVE_BACKUP_USB : SAVE_BACKUP_INTERNAL;
    DIR* dir = opendir(root);
    if (!dir) return;
    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr && g_saveCount < MAX_SAVES_LIST) {
        if (ent->d_name[0] == '.') continue;
        char full[384]; snprintf(full, sizeof(full), "%s/%s", root, ent->d_name);
        if (!dirExists(full)) continue;
        SaveBackupItem* it = &g_saveItems[g_saveCount++];
        memset(it, 0, sizeof(SaveBackupItem));
        snprintf(it->titleId, sizeof(it->titleId), "%s", ent->d_name);
        measureDirRecursive(full, &it->fileCount, &it->totalBytes, 0);
    }
    closedir(dir);
}

// ---------------------------------------------------------------------------
// REAL ACTIONS: Launch (X), Backup Save (TRI), Backup ALL (R3), Restore Save (R2)
// ---------------------------------------------------------------------------
static void launchGameByTitleId(const char* titleId) {
    if (!titleId || !titleId[0]) return;
    int mod = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) mod = sceKernelLoadStartModule("libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (mod < 0) {
        char msg[160]; snprintf(msg, sizeof(msg), "LAUNCH ERROR: MODULE 0X%08X", (unsigned int)mod);
        setToast(msg, true, 5000); return;
    }
    void *symInit = nullptr, *symLaunchSys = nullptr, *symLaunchLnc = nullptr;
    sceKernelDlsym(mod, "sceLncUtilInitialize", &symInit);
    sceKernelDlsym(mod, "sceSystemServiceLaunchApp", &symLaunchSys);
    sceKernelDlsym(mod, "sceLncUtilLaunchApp", &symLaunchLnc);
    if (symInit) ((LncInitFn)symInit)();

    NexoraLncAppParam param;
    memset(&param, 0, sizeof(param));
    param.sz = sizeof(NexoraLncAppParam);
    param.user_id = (uint32_t)g_userId;
    param.check_flag = 1;

    // Copy titleId first: calling launchGameByTitleId(g_lastPlayedId) would otherwise overlap src/dst in snprintf (UB/empty string)
    char idCopy[16];
    if (titleId != g_lastPlayedId) {
        snprintf(idCopy, sizeof(idCopy), "%s", titleId);
    } else {
        memcpy(idCopy, g_lastPlayedId, sizeof(idCopy));
        idCopy[sizeof(idCopy) - 1] = '\0';
    }
    if (idCopy[0] == '\0') {
        setToast("INVALID TITLE ID", true, 3000);
        return;
    }

    // Persist LAST PLAYED before launch because PS4 suspends/closes homebrew immediately
    if (titleId != g_lastPlayedId && strcmp(g_lastPlayedId, idCopy) != 0) {
        snprintf(g_lastPlayedId, sizeof(g_lastPlayedId), "%s", idCopy);
    }
    saveConfig();

    const char* argv[] = { nullptr };
    int32_t ret = -1;
    if (symLaunchSys) ret = ((LncLaunchFn)symLaunchSys)(idCopy, argv, &param);
    if ((ret < 0 || ((uint32_t)ret & 0x80000000U)) && symLaunchLnc) ret = ((LncLaunchFn)symLaunchLnc)(idCopy, argv, &param);

    char msg[160];
    if (ret < 0 || ((uint32_t)ret & 0x80000000U)) {
        snprintf(msg, sizeof(msg), "LAUNCH %s FAILED: 0X%08X", idCopy, (unsigned int)ret);
        setToast(msg, true, 5500);
    } else {
        snprintf(msg, sizeof(msg), "LAUNCHING %s...", idCopy);
        setToast(msg, false, 3000);
    }
}

static void copyDirRecursive(const char* srcDir, const char* dstDir, int* outFiles, uint64_t* outBytes, int depth) {
    if (depth > 8) return;
    DIR* dir = opendir(srcDir);
    if (!dir) return;
    mkdirRecursive(dstDir);
    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char srcChild[512], dstChild[512];
        snprintf(srcChild, sizeof(srcChild), "%s/%s", srcDir, ent->d_name);
        snprintf(dstChild, sizeof(dstChild), "%s/%s", dstDir, ent->d_name);
        struct stat st;
        if (stat(srcChild, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) copyDirRecursive(srcChild, dstChild, outFiles, outBytes, depth + 1);
        else if (S_ISREG(st.st_mode) && copyFileBinary(srcChild, dstChild, outBytes) && outFiles) (*outFiles)++;
    }
    closedir(dir);
}

static void backupSingleGameSaves(const char* titleId, int* outIntFiles, uint64_t* outIntBytes, int* outUsbFiles) {
    bool hasUsb = dirExists("/mnt/usb0");
    char internalDst[256], usbDst[256];
    snprintf(internalDst, sizeof(internalDst), "%s/%s", SAVE_BACKUP_INTERNAL, titleId);
    snprintf(usbDst, sizeof(usbDst), "%s/%s", SAVE_BACKUP_USB, titleId);
    DIR* homeDir = opendir("/user/home");
    if (!homeDir) return;
    struct dirent* userEnt;
    while ((userEnt = readdir(homeDir)) != nullptr) {
        if (userEnt->d_name[0] == '.') continue;
        char srcSave[384], srcMeta[384];
        snprintf(srcSave, sizeof(srcSave), "/user/home/%s/savedata/%s", userEnt->d_name, titleId);
        snprintf(srcMeta, sizeof(srcMeta), "/user/home/%s/savedata_meta/user/%s", userEnt->d_name, titleId);
        if (dirExists(srcSave)) {
            char dst[384]; snprintf(dst, sizeof(dst), "%s/%s/savedata", internalDst, userEnt->d_name);
            copyDirRecursive(srcSave, dst, outIntFiles, outIntBytes, 0);
            if (hasUsb) { snprintf(dst, sizeof(dst), "%s/%s/savedata", usbDst, userEnt->d_name); copyDirRecursive(srcSave, dst, outUsbFiles, nullptr, 0); }
        }
        if (dirExists(srcMeta)) {
            char dst[384]; snprintf(dst, sizeof(dst), "%s/%s/savedata_meta", internalDst, userEnt->d_name);
            copyDirRecursive(srcMeta, dst, outIntFiles, outIntBytes, 0);
            if (hasUsb) { snprintf(dst, sizeof(dst), "%s/%s/savedata_meta", usbDst, userEnt->d_name); copyDirRecursive(srcMeta, dst, outUsbFiles, nullptr, 0); }
        }
    }
    closedir(homeDir);
}

static void exportSelectedGameSaves(const GameEntry* ge) {
    if (!ge) return;
    int filesInt = 0, filesUsb = 0; uint64_t bytesInt = 0;
    backupSingleGameSaves(ge->titleId, &filesInt, &bytesInt, &filesUsb);
    char msg[220];
    if (filesInt == 0) { snprintf(msg, sizeof(msg), "NO SAVES FOUND FOR %s", ge->titleId); setToast(msg, true, 5000); }
    else {
        uint64_t kb = (bytesInt + 1023) / 1024;
        if (filesUsb > 0) snprintf(msg, sizeof(msg), "SAVED %d FILES (%llu KB) TO /DATA & USB0", filesInt, (unsigned long long)kb);
        else snprintf(msg, sizeof(msg), "SAVED %d FILES (%llu KB) -> /DATA/NEXORA_SAVES/%s", filesInt, (unsigned long long)kb, ge->titleId);
        setToast(msg, false, 6000);
    }
}

static void exportAllGamesSaves() {
    int totalGames = 0, totalFiles = 0, totalUsb = 0; uint64_t totalBytes = 0;
    for (int i = 0; i < g_gameCount; i++) {
        int before = totalFiles;
        backupSingleGameSaves(g_games[i].titleId, &totalFiles, &totalBytes, &totalUsb);
        if (totalFiles > before) totalGames++;
    }
    char msg[220];
    if (totalFiles == 0) setToast("NO GAME SAVES FOUND TO BACKUP", true, 5000);
    else {
        uint64_t kb = (totalBytes + 1023) / 1024;
        snprintf(msg, sizeof(msg), "ALL BACKUP: %d GAMES, %d FILES (%llu KB)%s", totalGames, totalFiles, (unsigned long long)kb, totalUsb > 0 ? " + USB0" : "");
        setToast(msg, false, 6500);
    }
}

static void restoreSavesFromRoot(const char* titleId, const char* srcRoot, const char* label) {
    int filesRestored = 0; uint64_t bytesRestored = 0;
    DIR* dir = opendir(srcRoot);
    if (!dir) { setToast("ERROR: CANNOT OPEN SAVE BACKUP DIR", true, 5000); return; }
    struct dirent* userEnt;
    while ((userEnt = readdir(dir)) != nullptr) {
        if (userEnt->d_name[0] == '.') continue;
        char bkpSave[384], bkpMeta[384];
        snprintf(bkpSave, sizeof(bkpSave), "%s/%s/savedata", srcRoot, userEnt->d_name);
        snprintf(bkpMeta, sizeof(bkpMeta), "%s/%s/savedata_meta", srcRoot, userEnt->d_name);
        if (dirExists(bkpSave)) {
            char dstSave[384]; snprintf(dstSave, sizeof(dstSave), "/user/home/%s/savedata/%s", userEnt->d_name, titleId);
            copyDirRecursive(bkpSave, dstSave, &filesRestored, &bytesRestored, 0);
        }
        if (dirExists(bkpMeta)) {
            char dstMeta[384]; snprintf(dstMeta, sizeof(dstMeta), "/user/home/%s/savedata_meta/user/%s", userEnt->d_name, titleId);
            copyDirRecursive(bkpMeta, dstMeta, &filesRestored, &bytesRestored, 0);
        }
    }
    closedir(dir);
    char msg[220];
    if (filesRestored == 0) setToast("BACKUP FOLDER IS EMPTY", true, 5000);
    else {
        snprintf(msg, sizeof(msg), "RESTORED %d FILES (%llu KB) FROM %s", filesRestored, (unsigned long long)((bytesRestored + 1023) / 1024), label);
        setToast(msg, false, 6000);
    }
}

static void restoreSelectedGameSaves(const char* titleId) {
    char usbSrc[256], intSrc[256];
    snprintf(usbSrc, sizeof(usbSrc), "%s/%s", SAVE_BACKUP_USB, titleId);
    snprintf(intSrc, sizeof(intSrc), "%s/%s", SAVE_BACKUP_INTERNAL, titleId);
    if (dirExists(usbSrc)) restoreSavesFromRoot(titleId, usbSrc, "USB0");
    else if (dirExists(intSrc)) restoreSavesFromRoot(titleId, intSrc, "/DATA");
    else { char msg[160]; snprintf(msg, sizeof(msg), "NO SAVE BACKUP FOR %s", titleId); setToast(msg, true, 5000); }
}

// ---------------------------------------------------------------------------
// Sort & Filter helpers
// ---------------------------------------------------------------------------
static const char* sortModeName() {
    switch (g_sortMode) {
        case SORT_NAME: return "NAME";
        case SORT_VERSION: return "VERSION";
        case SORT_FAV_FIRST: return "FAV FIRST";
        default: return "TITLE ID";
    }
}
static const char* filterModeName() {
    switch (g_filterMode) {
        case FILTER_INTERNAL: return "INTERNAL";
        case FILTER_EXTERNAL: return "EXTERNAL";
        default: return "ALL";
    }
}
static int compareSortedIndices(const void* a, const void* b) {
    const GameEntry* ga = &g_games[*(const int*)a];
    const GameEntry* gb = &g_games[*(const int*)b];
    if (g_sortMode == SORT_NAME) return icaseCmp(ga->title, gb->title);
    if (g_sortMode == SORT_VERSION) { int vc = strcmp(gb->version, ga->version); return vc ? vc : strcmp(ga->titleId, gb->titleId); }
    if (g_sortMode == SORT_FAV_FIRST) { if (ga->isFavorite != gb->isFavorite) return ga->isFavorite ? -1 : 1; return icaseCmp(ga->title, gb->title); }
    return strcmp(ga->titleId, gb->titleId);
}
static int buildFilteredIndices(int* outIdx, int maxOut, bool onlyFavs) {
    int count = 0;
    for (int i = 0; i < g_gameCount && count < maxOut; i++) {
        if (onlyFavs && !g_games[i].isFavorite) continue;
        if (g_filterMode == FILTER_INTERNAL && g_games[i].isExternal) continue;
        if (g_filterMode == FILTER_EXTERNAL && !g_games[i].isExternal) continue;
        outIdx[count++] = i;
    }
    if (count > 1) qsort(outIdx, count, sizeof(int), compareSortedIndices);
    return count;
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------
static void renderHeader(const char* subtitle) {
    const Theme& t = T();
    drawRect(0, 0, SCREEN_W, SCREEN_H, t.bgR, t.bgG, t.bgB);
    drawRect(0, 0, SCREEN_W, 118, t.hdrR, t.hdrG, t.hdrB);
    drawRect(0, 118, SCREEN_W, 3, t.accR, t.accG, t.accB);
    drawText("NEXORA", 60, 26, 5, t.accR, t.accG, t.accB);
    drawText("GAME STUDIO", 258, 40, 3, 210, 225, 245);
    drawText(APP_VERSION_STR, 478, 46, 2, 130, 245, 190);
    drawText(subtitle, 60, 82, 2, 155, 185, 220);
    char statBuf[96];
    snprintf(statBuf, sizeof(statBuf), "GAMES: %d  FAV: %d  %s", g_gameCount, g_favCount, t.name);
    drawText(statBuf, 1340, 44, 3, 200, 225, 248);
    if (g_dlActive.load()) {
        uint64_t b = g_dlBytes.load(), tot = g_dlTotal.load();
        double sp = getDlSpeed();
        char act[64];
        if (tot > 0) snprintf(act, sizeof(act), "DL %d%% %.1fMB/S", (int)((b * 100ULL) / tot), sp);
        else snprintf(act, sizeof(act), "DL %.1fMB", (double)b / 1048576.0);
        drawText(act, 1340, 82, 2, 80, 245, 175);
    } else if (g_uploadActive.load()) {
        uint64_t b = g_uploadBytes.load(), tot = g_uploadTotal.load();
        char act[64];
        if (tot > 0) snprintf(act, sizeof(act), "UP %d%% %.1fMB", (int)((b * 100ULL) / tot), (double)b / 1048576.0);
        else snprintf(act, sizeof(act), "UP %.1fMB", (double)b / 1048576.0);
        drawText(act, 1340, 82, 2, 255, 220, 100);
    }
}

static void renderFooter(const char* hints) {
    const Theme& t = T();
    drawRect(0, SCREEN_H - 76, SCREEN_W, 76, t.hdrR, t.hdrG, t.hdrB);
    drawRect(0, SCREEN_H - 76, SCREEN_W, 2, t.brdR, t.brdG, t.brdB);
    drawText(hints, 48, SCREEN_H - 48, 2, 200, 225, 248);
    char localToast[220];
    bool localErr = false;
    bool showToast = false;
    pthread_mutex_lock(&g_toastMutex);
    if (g_toastPending) {
        g_toastExpireMs = SDL_GetTicks() + g_toastDurationMs;
        g_toastPending = false;
    }
    if (g_toastText[0] != '\0' && SDL_GetTicks() < g_toastExpireMs) {
        snprintf(localToast, sizeof(localToast), "%s", g_toastText);
        localErr = g_toastIsError;
        showToast = true;
    }
    pthread_mutex_unlock(&g_toastMutex);
    if (showToast) {
        int bx = 60, by = SCREEN_H - 148, bw = SCREEN_W - 120, bh = 58;
        drawRect(bx, by, bw, bh, localErr ? 95 : 18, localErr ? 26 : 72, localErr ? 32 : 60);
        drawBorder(bx, by, bw, bh, localErr ? 255 : 50, localErr ? 100 : 240, localErr ? 110 : 180);
        drawTextClipped(localToast, bx + 24, by + 19, 3, 76, 255, 255, 255);
    }
}


// Pre-shaped connected Arabic pixel bitmaps (generated with NotoSansArabic-Bold + HarfBuzz)
static const int AR_GAMES_W = 59, AR_GAMES_H = 21;
static const char* AR_GAMES_ROWS[21] = {
    "...........................................##..............",
    "..........................................##...............",
    "...........................................###.............",
    "....................###...............##..####...###...###.",
    "....................###...............##...#.....###...###.",
    "....................###...............##.........###...###.",
    "....................###...............##...###...###...###.",
    "....................###...............###..####..###...###.",
    "................##..###.......####....###...########...###.",
    ".#.............###..###.....#######...###.....######...###.",
    ".###...........###..###....########...###......####....###.",
    ".##.............##..###....###...##...###.......####...###.",
    ".##.............###.###.....###.###...###......######..###.",
    ".###...........###..###......######...###....####.###..###.",
    ".#################...####################...#########..###.",
    "..###############....###################....#########..###.",
    "....###########.......########...######.....########...###.",
    "...........................................................",
    ".........#.................................................",
    "........###................................................",
    "........###................................................"
};

static const int AR_FAVS_W = 69, AR_FAVS_H = 16;
static const char* AR_FAVS_ROWS[16] = {
    ".....................................................................",
    "...##.##.............................................................",
    "...##.##.....##..........................#..................##...###.",
    ".............##...............#.........###.................##...###.",
    "......##.....##..............###........##..................##...###.",
    "......###....###.............##.............................##...###.",
    "....#####....###............................................###..###.",
    "..#######....###..............##.......####.................###..###.",
    ".########....###...........#######....######......####......###..###.",
    ".###..###....###..........########...########....######.....###..###.",
    ".##...###....###...###...####...###..###..###...#######.....###..###.",
    ".###..###....###...###..####....###..###..###...###..###....###..###.",
    ".########....###...###.####....####...#######..####..####...###..###.",
    ".##############################################################..###.",
    "....##########################################################...###.",
    "........######.####...##########.#######..######...####.#####....###."
};

static const int AR_PKG_W = 95, AR_PKG_H = 21;
static const char* AR_PKG_ROWS[21] = {
    "..................................#.........##.##..............................................",
    "..........................#......###........##.##.............................#................",
    ".........................###.....##..........................................###...............",
    "......#..................##..................................................##................",
    ".....###..........##..........................##.....................#.........................",
    "......##.........###............#####........###......#............#####............#####......",
    "..................##......##....########......##....#####.........#######.....##....########...",
    "..........##......###....###....##########....###...######........##..###....###....##########.",
    "..........###.....###....###..........####....###..###.###.............###...###..........####.",
    ".###......###.....###.....###........#####....###..###..###..........#.###....###........#####.",
    ".##.......##########......#######################..########.......########....##############...",
    ".##.......##########......############.#########...########......########.....############.....",
    "###.......#########......##########......######.....######......####.........##########........",
    ".###......###...........####..........................####......###.........####...............",
    ".###########..........#####........................######.......###.......#####................",
    "..#########....##..#######.........................#####........###......#####.................",
    "...#######.....######.##...........................###..........###.......##...................",
    "................#..#.............................................##............................",
    ".................................................................###...........................",
    ".................................................................###...........................",
    "..............................................................................................."
};

static const int AR_SYS_W = 49, AR_SYS_H = 22;
static const char* AR_SYS_ROWS[22] = {
    "...........###....##....................##...###.",
    "...........###....##....#...............##...###.",
    "...........###....##...###..............##...###.",
    "...........###....##....##........#.....##...###.",
    "...........###....##.............###....###..###.",
    ".....#.....###....##....###.......##....###..###.",
    "...#####...###....###.######............###..###.",
    "..#######..###....###########...........###..###.",
    "..##..###..###....#####...###.....##....###..###.",
    ".......###.###....####.....##....###....###..###.",
    ".....#.###.###....###.....###....###....###..###.",
    "..########..###############################..###.",
    ".########...##############################...###.",
    "####.........############..#######..#####....###.",
    "###..............................................",
    "###..............................................",
    "###..............................................",
    "###..............................................",
    ".##..............................................",
    ".###.............................................",
    ".###.............................................",
    "................................................."
};


// Full Connected Pixel Arabic UI Sprites (NotoSansArabic-Bold + HarfBuzz)
static const int AR_WELCOME_W = 62, AR_WELCOME_H = 22;
static const char* AR_WELCOME_ROWS[22] = {
    "..............................................................",
    ".........................###..................................",
    "..............................................................",
    ".........................###..................................",
    "..............................................................",
    "..............................................................",
    "...........###............##..................................",
    "...........###............##..................................",
    "........#...##............##..................................",
    ".......##...##............##..................................",
    "......##....##............##..................................",
    ".......##...##...###......##.........####................###..",
    ".##....##...##....##......###........#######....##......#####.",
    ".##...###...##....##......###...##.......#####..##.....###.##.",
    "###.........##....##......###...##........####..##.....##..###",
    ".###.......####...##......###..####....#####....###...###..##.",
    ".###################.......###############......#############.",
    "...#########..#####........#####..######........#######.####..",
    "...............................................###............",
    ".............................................####.............",
    ".................##.............##...........###..............",
    ".................##.............##...........#................"
};

static const int AR_HERO_W = 163, AR_HERO_H = 27;
static const char* AR_HERO_ROWS[27] = {
    "...............................................................................................................................................................###.",
    "..............................................................................................................................................................####.",
    "..............................................................................................................................................................##...",
    "...............................................................................................................................................................##..",
    "..............................................................................................................................................................#####",
    "..............................................................................................................................................................##...",
    ".....................###...........................###..................................................................###..........###.................###.......",
    ".....................###...........................###..................................................................###..........###.................###...###.",
    ".....................###...........................####.................................................................###..........####................###...###.",
    "................#....###.....##..##................####............................................................#....###..........####................###...###.",
    "..............####...###.....###.###...............####..........................................................####...###..........####................###...####",
    "..............###....###.....##..##................####..........................................................###....###..........####.......####.....###...####",
    "..............##.....###.............######........####..........................................................##.....###....###...####.....#######....###...####",
    "..............###....###.............########.......###...................##........####.........................###....###....###....###....#########...###...####",
    "......###.....####...###.......##....#########......###...................##.......######................###.....####...###....####...###...####...###...###...####",
    "......###....####....###......####.........######...###.....###....###....###.....########...............###....####....###....####...###...####...###...###...####",
    "......###....###.....###......###...........#####...###.....###....###....###.....###..####..............###....###.....###.....###...###....####.####...###....###",
    "......###............####.....###..........######...###.....###....###....###....####...###..............###............####....###...###.....#######....###....###",
    ".##...#####.........#####....#####......#######.....###....####...####...#####..#####...###........##....#####.........#####...####...###.....#######....###....###",
    "####..#######################################.......######################################........####...##########################...######################....###",
    "####...####################################.........#######################.##############........####....########################....######################....###",
    ".###.....############...######...########.............######..#####..#####...#####..#####..........###......############...#####........#######....#######......###",
    "...................................................................................................................................................................",
    "...................................................................................................................................................................",
    "...............................................................................................................................##..................................",
    "..............................................................................................................................###..................................",
    "...............................................................................................................................##.................................."
};

static const int AR_HOME_SUB_W = 108, AR_HOME_SUB_H = 17;
static const char* AR_HOME_SUB_ROWS[17] = {
    ".........................................................................................#..................",
    "..................#......##..##.............##.......##..................................#...##.............",
    "..............##..##.....##..##.............##.......##......................................##.............",
    "............####.........##..##..........#..##..##...##..........................#.#....##...##.............",
    "..........####...........##..##.........##..##..##...##..........................#.##..####..##.............",
    "..........###......##....##..##.........##..##.......##....##...###....................##.##.##.........##..",
    "...........###.....###...##..##.....#...##...#..##...##...####..#####............###...##.##.##....#...####.",
    "............###.....##...##..##....##...#....#..##...##..##.##.....####.........#####..#####.##...##...##.##",
    ".#...........##.....##...##..##....###......##..##...##..##.##.....####.........##.##...####.##...###.##..##",
    "##.....########..##########..##.....##########...##..################.......##..###########..##....#########",
    "##.....#######...#########...##......########...##....#############........##....#########...##...#########.",
    "###.....##.....................................###.......##..##............##......##............###........",
    ".########.....................................###.........#####...#.........##....##............###.........",
    "..######......................................#............###....##........########............#...........",
    "..............................................................................####..........................",
    "...#..#.....................................................................................................",
    "...####....................................................................................................."
};

static const int AR_DESC_1_W = 132, AR_DESC_1_H = 16;
static const char* AR_DESC_1_ROWS[16] = {
    "................................................................................##..................................................",
    "................................................................................#...................................................",
    "..#.#...........................................................................###.................................................",
    "..#.##..............##................................##..........................................##...................#............",
    "................#...##....#...........................##..#...........#.#........##...............##.........#.........#.......##.#.",
    "....#...........#...##...##..................#.#......##..##..........#.#........##...............##.........##.......#.#.......#.#.",
    "....##..............##.......................#.#......##.........................##...............##..................#.#...........",
    "..####.........###..##...###.......................#..##..##..........###....#...##...............##........####.................#..",
    ".##.##........#####.##...#####...........#.........#..##..##...###...#####...##..##...............##.......#####...........##....##.",
    "##..##...##...##.##.##......####........##.........##.##..##..#####..##.##...##..##...............##...##..##..#...##..##..##....##.",
    "######...##...##.##.##......####....##..###.......###.##...#..##.##..##.##...##..##....##...#.....##...##...####..##...##..##....##.",
    ".#############################......##...###########..######..#################..##....##..##.....#################################.",
    ".....####.###########.######........##....#########....####...################...##....##..##.....#####.#####.#####.###.###.######..",
    "................................................................##.........................###...###................................",
    "........#.#..................................................#####.........#..#.............#######...#.#...........................",
    "........#.#...................................................##...........####..............#####....#.#..........................."
};

static const int AR_DESC_2_W = 123, AR_DESC_2_H = 15;
static const char* AR_DESC_2_ROWS[15] = {
    "................................................................................................................#..........",
    "..................................#.#..........................................................................#...........",
    ".........##...............##......#.##..##...............................##..##..................##.........##.###.......##",
    ".........##...............##............##..........##......#............##..##..................##.........##......##...##",
    "......#..##...............##........#...##..........##......#............##..##..................##.........##..#...##...##",
    ".....##..##...............##........##..##...............................##..##..................##.........##..###.##...##",
    ".....##..##....#....##....##......####..##..........###....###.....##....##..##...............#..##...####..##...#####...##",
    ".#...##...#....##...###...##.....##.##..##........######..#####...####...##..##.....#.........#..##..#####..##....###....##",
    "##...#....##...##....##...##....##..##..##...##..###..##..##.##..##..##..##..##....##.........##.##..##..#..##.....###...##",
    "###......###...##....##...##....######..##...##.###...##..##.##..##..##..##..##....###.......###.##...####..##...#####...##",
    ".################.##########.....##########################################..##.....###########..#############...#####...##",
    "..########.#####..#########..........####.####.###################.#######...##......#########....#####.#####...######...##",
    "...........................................................................................................................",
    ".............#..#........................................................................#.................................",
    ".............####........................................................................#................................."
};

static const int AR_DESC_3_W = 131, AR_DESC_3_H = 15;
static const char* AR_DESC_3_ROWS[15] = {
    "..............##................................##..##................................##..##.......................................",
    "..............##...................#............##..##................................##..##...............................##.##.#.",
    ".....#.#......##...#.........#....##......#..#..##..##...................#............##..##.........#.#...................###.#.#.",
    ".....#.#......##...#.........##...........####..##..##...................##...........##..##.........#.##.................####.....",
    "...........#..##........#.........###...........##..##............###........###......##..##....................................#..",
    ".#.........#..##........##....#...#####....#....##..##..###......#####....#..#####....##..##.....#.........................#....##.",
    "##.........##.##...##...##...##......####..##...##..##.####..........##..##.....####..##..##....##.........##....##...##...##...##.",
    "###.......###.##..###...##...###.....####..##...##..##.##.##......#####..###....####..##..##....###.......###....##..###...##...##.",
    ".###########..############....####################..##.#####.....######...##############..##.....#################################.",
    "..#########....####.#####....########..####.#####...##.#####....###......#######..#####...##......########...####.####.####.#####..",
    "............................###..........................##.....##......###........................................................",
    "......................#..#.###........................#####.....##.....###......................................#.#...#............",
    "......................####.#...........................##.......##.....#........................................#.#...#............",
    ".................................................................##................................................................",
    ".................................................................#................................................................."
};

static const int AR_DESC_4_W = 115, AR_DESC_4_H = 15;
static const char* AR_DESC_4_ROWS[15] = {
    "........##..##.............##..##.....................##.........##..##.........#..#.......##................##..##",
    "........##..##..##.........##..##.....................##.........##..##.........####.......##................##..##",
    "........##..##..##.....#...##..##.....................##.........##..##....................##................##..##",
    "........##..##.........#...##..##.....................##.........##..##..........#.........##................##..##",
    "..###...##..##..###........##..##...........##........##....##...##..##..........##........##.......###......##..##",
    ".#####..##..########.......##..##...........###..##...##...####..##..##.........####...##..##...#...#####....##..##",
    ".....##.##..####..##...##..##..##............##..##...##..##.##..##..##.........#..##..##..##..##......####..##..##",
    "..#####.##..###...##..###..##..##.....##.....##..##...##..##.##..##..##.....##.##..##..##..##..###.....####..##..##",
    ".######.#####################..##.....##..#####...##..#############..##.....##.#####....##.##...###############..##",
    "###......##############.####...##.....##..####...##....###########...##.....##..####...##..##..########..#####...##",
    "##..............................................###.......##..##......................###.....###..................",
    "##.............................................###.........#####.....................###.....###...................",
    "##.............................................#............###......................#.......#.....................",
    ".##................................................................................................................",
    ".#................................................................................................................."
};

static const int AR_RESUME_HINT_W = 191, AR_RESUME_HINT_H = 18;
static const char* AR_RESUME_HINT_ROWS[18] = {
    "...............................................................................................................................................................................................",
    ".###...........................................................................................................................................................................................",
    ".##............................................................................................................................................................................................",
    "...............................................................................................................................................................................................",
    "..................#........#.#....................................####.........................................................................................................................",
    ".##...............#........#.##...............##................................##....................#............##..........#.........##....................##............................##",
    ".##...........................................##............#......##...........##.........#..........#............##..........##........##....##..............##..........#...........##....##",
    ".##..............##..........#................##...........##......##...........##.........##........#.#......#..#.##.........#.#........##....###..............#..........##..........##....##",
    ".##.............####.........##...............##...................##...........##...................#.#......####.##.........####.......##...####..............#............................##",
    ".##.............##.##......####.........####..##...........###.....##...........##........####.....................##....................##..........##.........##.###....####.........###...##",
    ".##..##....###..##.##.....##.##........#####..##.......#...#####...##...........##.......#####............##...#...##.....#..............##....#....####........#######..#####.......######..##",
    ".##..##...#####.#####....##..##....##..##..#..##......##......####.##...........##...##..##..#....##..##..##...##..##....##.........##...##....##...##.##.......###..##..##..#..##..###..##..##",
    ".##..##...##.##..####....######...###...####..##......###.....####.##.....#.....##...##...####...##...##..##...##..##....###.......###...##....##..##..##.......##...##...####..##.###...##..##",
    ".##...##..##########......######################.......#########...##....##.....#####################################.....###############################....##############################..##",
    ".##..##...#########...........#####.#####.#####.......########.....##....##.....#####.#####.######.###.###.####.####.......########...####.####.########.....##############.#####.#######....##",
    "....###.....##.......................................###.................###...###.............................................................................................................",
    "...###...#####.....................#................###...................#######...#.#........................................................................................................",
    "...#......##.......................#................#......................#####....#.#........................................................................................................"
};

static const int AR_RESUME_NONE_W = 139, AR_RESUME_NONE_H = 18;
static const char* AR_RESUME_NONE_ROWS[18] = {
    "......................................................................................................................................##...",
    "......................................................................................##.##..........................................#.###.",
    ".......................................................................##.............##.##.................###............................",
    ".......................................................................##...................................###...............##.......##..",
    ".......................................................................###...............##.................###...............##.......##..",
    "..................................................................###..###......##.......##.................###........................##..",
    "....##......####...............##.................................####.##.......###....####...........####..###........................##..",
    "....##.....######..###.........##....####................##.........#####........#...######..........######.###..............####......##..",
    "....###...###.###...##.........###...#######....####.....###.........####............###.##.........###.###..##........##....#######...##..",
    ".....##...###..##...##..........##.......#####.######....###..........###...........###..##...##....###..##..##........##........#####.##..",
    ".....###...######...##..........###.......####.##..##....###.........#####..........#######...##.....######..##........##.........####.##..",
    ".....###...#####....##..........###....#####...##..##....###.......###..##.......#...#######.####....#####..###........###.....#####...##..",
    ".#####################......##############.....############........#######......###...#########################........###########.....##..",
    ".#####.######.#######.......#####.######........##########.........######.......##........####..#######.######.........#########.......###.",
    "..................................................###.................................................................###..................",
    "...............................................#####................................................................####...................",
    "...................##...................##.....####....##.##..................................##....................###....................",
    "...................##...................##.............##.##..................................##....................#......................"
};

static const int AR_DETAILS_W = 97, AR_DETAILS_H = 18;
static const char* AR_DETAILS_ROWS[18] = {
    ".................................................................................................",
    "..##.##..........................................................................................",
    "..##.##..................###..###..##..............###........................##.................",
    ".........................###..###..##..............###........................##......##....####.",
    ".....##..................###..###..##..............###........................##......##....#.##.",
    ".....##..................###..###..##...............##........................##.................",
    "...####...........####...###..###..##...............##........................##......###.....#..",
    ".######..........######..###..###..##...............##.................#####..##.....#####...##..",
    ".###.##.........###.###...##...##..##...............##................#######.###...###.##...###.",
    "###..##....##...###..##...##...##..##...............##...###....##...###..###.###...##..###..###.",
    "#######....##....######...##...##..##.......#.......##...###....##..###....##.###...###.##...###.",
    ".#######..####...#####...####.###..##.......##......###.####...###.###...####.###...######...###.",
    "..###############################..###.....###......########################...################..",
    "......#####..######.######.#####...###.....###......######.#####..########.....###############...",
    "...........................................###.....###...........................................",
    "............................................###...###............................................",
    "...........##...............................#########...####.....................................",
    "...........##.................................#####.....##.#....................................."
};

static const int AR_VER_W = 41, AR_VER_H = 14;
static const char* AR_VER_ROWS[14] = {
    ".......##..............................##",
    ".......##..........................##..##",
    ".......##......................#...##..##",
    ".......##......................###.##..##",
    ".......##....##..........###....#####..##",
    "...##..##....###.......######....###...##",
    "...##..##.....##..##..###..##.....###..##",
    "...##..##.....##..##.###...##...#####..##",
    "....##.##..##################...#####..##",
    "...##..##..########.#######....######..##",
    "..###...........................#........",
    ".###...........................#.........",
    ".#.............................###.......",
    "........................................."
};

static const int AR_SIZE_W = 60, AR_SIZE_H = 17;
static const char* AR_SIZE_ROWS[17] = {
    "..#.#.......................................................",
    "..#.##..............##...##..##.............................",
    "....................##...##..##.............................",
    "....#...............##...##..##.............................",
    "....##..............##...##..##.............................",
    "..####........####..##...##..##........##...###......###....",
    ".##.##.......#####..##...##..##......#####..#####....#####..",
    "##..##...##..##..#..##...##..##.....###.##.....####.....####",
    "######..###...####..##...##..##.....###..##....####.....####",
    ".##########################..##....#######################..",
    ".....####.#####.#####.####...##....##.#########..#######....",
    "...................................##.......................",
    ".........#.........................##.........#.............",
    ".........#.........................##.........#.............",
    "....................................##......................",
    "....................................##......................",
    "............................................................"
};

static const int AR_FAV_W = 39, AR_FAV_H = 11;
static const char* AR_FAV_ROWS[11] = {
    "..#.#..................................",
    "..#.##..##.............................",
    "........##..........##......#..........",
    "....#...##..........##......#..........",
    "....##..##.............................",
    "..####..##..........###....###.....##..",
    ".##.##..##........######..#####...####.",
    "##..##..##...##..###..##..##.##...##.##",
    "######..##...##.###...##..##.##..##..##",
    ".######################################",
    ".....####.####.#######################."
};

static const int AR_TITLE_W = 32, AR_TITLE_H = 16;
static const char* AR_TITLE_ROWS[16] = {
    "..............................##",
    "..........................##..##",
    "......................#...##..##",
    "......................###.##..##",
    "....##............##...#####..##",
    "..#####...........##....###...##",
    ".###.##....##..##..##....###..##",
    ".###..##..##...##..##..#####..##",
    "####################...#####..##",
    "##.########.###.####..######..##",
    "##..............................",
    "##..............................",
    "##..............................",
    ".##.............................",
    ".##.............................",
    "................................"
};

static const int AR_TID_W = 53, AR_TID_H = 14;
static const char* AR_TID_ROWS[14] = {
    "..#.#................................................",
    "..#.##..............##...##..##......................",
    "....................##...##..##......................",
    "....#...............##...##..##......#...............",
    "....##..............##...##..##......##..............",
    "..####........####..##...##..##............##........",
    ".##.##.......#####..##...##..##.......#...####....##.",
    "##..##...##..##..#..##...##..##......##...##.##...##.",
    "######..###...####..##...##..##......###.##..##...##.",
    ".##########################..##.......#########....##",
    ".....####.#####.#####.####...##......#########....##.",
    "....................................###..........###.",
    ".........#.........................###..........###..",
    ".........#.........................#............#...."
};

static const int AR_STOR_W = 73, AR_STOR_H = 13;
static const char* AR_STOR_ROWS[13] = {
    "....................................##..##..............##...............",
    ".......................#............##..##..............##.....##........",
    ".................#....##......#..#..##..##..............##...####........",
    "....#............##...........####..##..##........#.....##.####..........",
    "....#.......#.........###...........##..##........#.....##.###.......##..",
    "............##....#...#####....#....##..##...........#..##..###.....####.",
    ".......##...##...##......####..##...##..##..........###.##...###....##.##",
    ".#.....##...##...###.....####..##...##..##.....#.....##.##....##...##..##",
    "##.....#######....####################..##....##.....##.#################",
    "##.....######....########..####.#####...##....##.....##..######.########.",
    "###....##.......###...........................###...###..................",
    ".#######..#..#.###.............................#######...................",
    "..#####...####.#................................#####...................."
};

static const int AR_SAVEPATH_W = 75, AR_SAVEPATH_H = 13;
static const char* AR_SAVEPATH_ROWS[13] = {
    "....................................##..##..........##.....................",
    ".......................#............##..##..........##.....................",
    ".................#....##......#..#..##..##..........##.....................",
    "....#............##...........####..##..##..........##.....................",
    "....#.......#.........###...........##..##..........##.................##..",
    "............##....#...#####....#....##..##......##..##...........##...####.",
    ".......##...##...##......####..##...##..##......##..##...##..##..##...##.##",
    ".#.....##...##...###.....####..##...##..##......##..##..##...##..##..##..##",
    "##.....#######....####################..##.......##.#######################",
    "##.....######....########..####.#####...##......##...####.###.###.########.",
    "###....##.......###............................###.........................",
    ".#######..#..#.###............................###..........................",
    "..#####...####.#..............................#............................"
};

static const int AR_EMPTY_LIST_W = 200, AR_EMPTY_LIST_H = 16;
static const char* AR_EMPTY_LIST_ROWS[16] = {
    ".......................................................................##...............................................................................................................................",
    ".......................................................................#................................................................................................................................",
    ".......................................................................###..............................................................................................................................",
    "...................................##...##.....######.....#...............................##.........##..##..................................##.....######...###........##............................##",
    "..............................#....##...##.....#....#...###.............##................##....#....##..##........................#.........##.....#....#..#####.......##..........#...........##....##",
    "..............................#....##...##.....#....#..####.............##...........#..#.##....#....##..##........................##...#..#.##.....#....#.....###.......#..........##..........##....##",
    "...................................##...##.....#....#..####.............##...........####.##.........##..##.............................####.##.....#....#.....##........#............................##",
    "..............###...###......###...##...##.....#....#....##.............##................##...###...##..##.......................####.......##.....#....#...####........##.###....####.........###...##",
    "............######..#####...#####..##...##.....#....#....##.......###...##.......#....#...##..#####..##..##.......#..............#####...#...##.....#....#...####........#######..#####.......######..##",
    ".......##..###..##.....####.##.##..##...##.....#....#....##......####...##......##....##..##..##.##..##..##......##....##...##...##..#...##..##.....#....#.....###.......###..##..##..#..##..###..##..##",
    ".#.....##.###...##.....####.##.##..##...##.....#....#....##......##.##..##......###...##..##..##.##..##..##......###...##...##....####...##..##.....#....#......##.......##...##...####..##.###...##..##",
    "##.....###################################.....#....#....##......#####..##.......######################..##.......#############################.....#....#.#######....##############################..##",
    "##.....################..###########.####......######....##......#####..##......######.####.##########...##......######.####.######.#####.####......######..#####.....##############.#####.#######....##",
    "###....##..........................................................##..........###..............................###.....................................................................................",
    ".#######........................................................#####.........###..............................###....#.#..#.#..........................................................................",
    "..#####..........................................................##...........#................................#......#.#..#.#.........................................................................."
};

static const int AR_HDR_PKG_W = 196, AR_HDR_PKG_H = 18;
static const char* AR_HDR_PKG_ROWS[18] = {
    "#######...#######..#######...#######....###.........#######......#######...#######...#######..#######...#######................................###..##..............................................",
    "#.....#...#.....#..#.....#...#.....#...#####........#.....#......#.....#...#.....#...#.....#..#.....#...#.....#................................###..##.................................##...........",
    "#.....#...#.....#..#.....#...#.....#..###.###.......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#................###.............###..##..........................#.#....##...........",
    "#.....#...#.....#..#.....#...#.....#..##...##.......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#.................#..............###..##............##.##.......####....#.##..........",
    "#.....#...#.....#..#.....#...#.....#..##...###......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#................................###..##............##.##........#......#.##..........",
    "#.....#...#.....#..#.....#...#.....#..##...###......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#.........####.........####......###..##.........................................###..",
    "#.....#...#.....#..#.....#...#.....#..##...###......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#........#####....##...#######....##..##.......##...............................#####.",
    "#.....#...#.....#..#.....#...#.....#..##...###......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#.......##..###...##.......#####..##..##.......##...........##....##....###....###.##.",
    "#.....#...#.....#..#.....#...#.....#..##...##.......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#............##...##........####..##..##......###..........###....##....###....##..###",
    "#.....#...#.....#..#.....#...#.....#..###.###.......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#........######...###....######..###..##.......###......#######..####..####...###..##.",
    "#.....#...#.....#..#.....#...#.....#...######.......#.....#......#.....#...#.....#...#.....#..#.....#...#.....#.......#######...##################..###......#############.########################.",
    "#######...#######..#######...#######....####........#######......#######...#######...#######..#######...#######......###........########....#####...###........#########....####..#####.#####.####..",
    ".....................................................................................................................###.......###..................................................................",
    ".....................................................................................................................###.....####...................................................................",
    ".....................................................................................................................###.....###................................................##..................",
    ".....................................................................................................................###.....#..................................................##..................",
    "......................................................................................................................##............................................................................",
    "......................................................................................................................##............................................................................"
};

static const int AR_HDR_SYS_W = 168, AR_HDR_SYS_H = 18;
static const char* AR_HDR_SYS_ROWS[18] = {
    "...........................................###..##.........................................................###..##.......................##...###................###.##.",
    ".....................................##....###..##.........................................##..............###..##.......................##...###..##............###.##.",
    ".....................................##....###..##..................................###....##..............###..##.......................##...###..##............###.##.",
    "...........................................###..##..................##...............#...............##.##.###..##.......................##...###..........##....###.##.",
    ".....................................###...###..##..................##...............................##.##.###..##.......................##...###..........##....###.##.",
    ".................####...####........#####..###..##............................##..........####.............###..##................####...##...###.#####..........###.##.",
    "...............#######..#######....###.##...##..##...####.....................###....##...#######...........##..##...####........#####...###..##########..........##.##.",
    "........###...###..###......#####..##..###..##..##..######.............###....###....##.......#####...###...##..##..######......##..###..###...####...##...##.....##.##.",
    ".#......###..###....##.......####..###.##...##..##..##..##......#......###....###....##........####...###...##..##..##..##...........##..###...###....##...##.....##.##.",
    ".##......######...####....######...######..###..##..##..##......##......###...###....###....######...####..###..##..##..##.......######..###..###...####..####...###.##.",
    "###......#####################################..###.######.....###......########.....#########################..###.######......#######...##########################.###",
    "###......##################....##############...###..#####.....###......#######......########....######.#####...###..#####.....###........###########.#####..######..###",
    ".###....###............................................###......###....###..........###................................###.....###......................................",
    ".#########..........................................#####.......#########.........####..............................#####......###......................................",
    "..#######...........................................####.........#######....##.##.###...............................####.......###......................................",
    "............................................................................##.##.#............................................###......................................",
    "................................................................................................................................##......................................",
    "................................................................................................................................##......................................"
};

static const int AR_SYS_CON_W = 137, AR_SYS_CON_H = 18;
static const char* AR_SYS_CON_ROWS[18] = {
    ".........................................................................................................................................",
    "...............................................................................................................##.##.....................",
    "............................................###..##.....................##......................###..##........##.##...###.##............",
    "............................##..............###..##.....................##......................###..##................###.##............",
    ".....................###....##..............###..##................##...##......................###..##...........##...###.##............",
    ".....##...............#..............##.##..###..##................##...##......................###..##...........##...###.##............",
    ".....##..............................##.##..###..##.....................##......###.............###..##.........####...###.##............",
    "...............##..........####.............###..##.....................##.....####...####......###..##.......######...###.##...####.....",
    "...............###....##...#######...........##..##...####.........##...###...######..#######....##..##.......###.##....##.###..#######..",
    "........###....###....##.......#####..###....##..##..######........##...###...##.###......#####..##..##......###..##....##.###......#####",
    ".#......###....###....##........####..###....##..##..##..##........##...###..###.##........####..##..##......#######....##.###.......####",
    ".##......###...###....###....######..####...###..##..##..##........###..###..######.....######..###..##.......#######..###.###....#####..",
    "###......########.....#########################..###.######........###...##########################..###.......###########..#########....",
    "###......#######......########....#####.######...###..#####........##....################....#####...###...........######...#######......",
    ".###....###..........###................................###.......###........###..##.....................................................",
    ".#########.........####..............................#####......####..........######.....................................................",
    "..#######....##.##.###...............................####.......###............#####.....##..............................................",
    ".............##.##.#............................................#........................#..............................................."
};

static const int AR_SYS_PAD_W = 183, AR_SYS_PAD_H = 21;
static const char* AR_SYS_PAD_ROWS[21] = {
    ".......................................................................................................................................................................................",
    "........................................................##.##..........................................................................................................................",
    ".................................###..##................##.##......................................###..##..................................................###.##.....................",
    ".................................###..##...........................................................###..##............................###...................###.##.....................",
    ".................................###..##...................##......................................###..##..........................#####...................###.##.....................",
    ".................................###..##...................##......................................###..##.........................####..............##.##..###.##.....................",
    ".................................###..##.................####......................................###..##........................###................##.##..###.##..........##.........",
    "....................##...........###..##...............######...####........................###....###..##.................####....###.....####.............###.##..........##.....##..",
    ".##.................###...####....##..##....####.......###.##...#######....####.....##.....#####....##..##...####.........#####.....###....#######...........##.##..........###....###.",
    ".##...........##....###..######...##..##...######.....###..##.......#####.######....##....##.###....##..##..######.......###.###.....##........#####..###....##.##...........##....###.",
    "###..........###....###..##..##...##..##...##..##.....#######........####.##..##....##...###..###...##..##..##..##......####..##.....###........####..###....##.##...........###...###.",
    ".###......#######...###..##..##..###..##...##..##......#######....#####...##..##....###..####.###..###..##..##..##......#####.###....####....######..####...###.##...........###...###.",
    ".#############.#######...###########..###..######.......#############.....######....##################..###.######.....########################################.###......############..",
    "...#########....#####.....#########...###...#####...........#######........#####....######..###.#####...###..#####.....###.####.#######.######....#####.######..###......#####.#####...",
    "............................###...............###............................###...###.........................###.....###.............................................................",
    ".........................#####.............#####..........................#####..####.......................#####......###.............................................................",
    ".......##.........##.##..####..............####...........................####...###........................####.......###.......................................................##.##.",
    ".......##.........##.##..........................................................#......................................##.......................................................##.##.",
    "........................................................................................................................##.............................................................",
    "........................................................................................................................##.............................................................",
    "......................................................................................................................................................................................."
};

static const int AR_SYS_BK1_W = 199, AR_SYS_BK1_H = 19;
static const char* AR_SYS_BK1_ROWS[19] = {
    "...........................................................................................................................##..........................................................................",
    "...........................................................................................................................#...........................................................................",
    "...........................................................................................................................###.........................................................................",
    "...........##........##.............................##........#........................##..##......######..###..........................#........##....................##............................##",
    "...........##........##.........................##..##.......##........................##..##......#....#.#####.............##..........##.......##....##..............##..........#............##...##",
    "...........##........##.......#..#..........#...##..##.............................#...##..##......#....#....###............##.........#.#.......##....###..............#..........##...........##...##",
    "...........##........##.......####..........###.##..##.....###.....................#...##..##......#....#....##.............##.........####......##...####..............#............................##",
    "...........##..###...##.............###......#####..##.....#####.......................##..##......#....#..####.............##...................##..........##.........##.###....####..........###..##",
    "...........########..##........#....#####.....###...##........####............##.......##..##......#....#..####.......###...##.....#.............##....#....####........#######..#####........######.##",
    "...........####..##..##...##...##......####....###..##.......#####....##..##..##...##..##..##......#....#....###.....####...##....##.........##..##....##...##.##.......###..##..##..#...##..###..##.##",
    ".#.........###...##..##...##...##......####..#####..##......###.##...##...##..##..###..##..##......#....#.....##.....##.##..##....###.......###..##....##..##..##.......##...##...####...##.###...##.##",
    "##.....###########...####################....#####..##.....###..#############################......#....########.....#####..##.....##############################....###############################.##",
    "##.....##########.....####.####.#######.....######..##....###....#####.###.###.####.####.###.......######.#####......#####..##......########...###.####.########.....##############.######.#######...##",
    "###.....##................................................##...........................................................##..............................................................................",
    ".########................#.#..............................##........................................................#####..............................................................................",
    "..######.................#.#..............................###........................................................##................................................................................",
    "...........................................................#######.....................................................................................................................................",
    "...#..#.....................................................######.....................................................................................................................................",
    "...####................................................................................................................................................................................................"
};

static const int AR_SYS_BK2_W = 230, AR_SYS_BK2_H = 17;
static const char* AR_SYS_BK2_ROWS[17] = {
    "..........................................................................................................................................#...........................................................................................",
    ".........................................................................................................................................#............................................................................................",
    "...........#...........##..........##.##.................##..................##..##...............##..##..................##..........##.###......##..................##..............................................................",
    "...........#...........##.....#....##.##.................##..................##..##................#..##..................##..........##......##..##..................##...................#......##.#................................",
    "..........#.#......#....#.....#....##.##.............##..##..................##..##................#..##..................##..........##..#...##..##.........#.#......##....#........#....##.......#.#................................",
    "..........#.#......##...##.........##.##.............##..##..................##..##................##.##..................##..........##..###.##..##.........#.#......##....#........##...............................................",
    "...............##...##..##...###...##.##.................##....##....###.....##..##................##.##...............#..##....####..##...#####..##...............#..##.........#........###.......#.......####.........##....###....",
    "...............##....#####..#####..##.##...###.......##..##...####...#####...##..##................##.##.....#.........#..##...#####..##....###...##.....#.........#..##.........##...#...#####.....##.....######.......####...#####..",
    ".......##..##..##....#####..##.##..##.##..####.......##..##..##.##......####.##..##................##.##....##.........##.##...##..#..##.....###..##....##.........##.##....##...##..##......####...##.....##..##..##..##..##.....####",
    ".#.....##..##..##.....####..##.##..##.##..##.##......##..##..##.##......####.##..##.....#..........##.##....###.......###.##....####..##...#####..##....###.......###.##...###...##..###.....####...##......####...##..##..##.....####",
    "##.....##########..##################.##..#####.......##.######################..##....##.....######..##.....###########..##############...#####..##.....###########..#############...################......########################..",
    "##.....#########...####.############..##..#####......##...##############..####...##....##.....######..##......#########....######.#####...######..##......#########....#####.#####...########..######......########.####.#########....",
    "###....##...................................##......###......##..##....................###.....##.....##............................................................................###...................###.........................",
    ".#######.................................#####.....###........#####....#................########......#...........#............................................................#..####....................##......#.#............#....",
    "..#####...................................##.......#...........###.....#.................######.......##..........#............................................................#####......................##......#.#............##...",
    "...........................................................................................................................................................................................................######.....................",
    "............................................................................................................................................................................................................#####....................."
};

static const int AR_SYS_FANH_W = 241, AR_SYS_FANH_H = 14;
static const char* AR_SYS_FANH_ROWS[14] = {
    ".............................................................#.#...........................................#.#...................................................................................................................................",
    "######..######..###.......................###...######.......#.##..............................##..##......#.##............................................................##..................................######.......##...................",
    "#....#.#######.#####...............####..#####..#....#.........................................##..##...........................................................#..........##..................................#....#.......##...................",
    "#....#......##.##.###.............###....##.###.#....#.........#...............................##..##........#..................................................##....#..#.##..................................#....#.......##...................",
    "#....#.....##.##...##.............##.....##..##.#....#.........##..............................##..##........##.....##................................................####.##........#.........................#....#.......##...................",
    "#....#.....##.###..##.............#####.##...##.#....#.......####..###...................##....##..##......####...####................##.......................####........##........#..............##.....#...#....#.......##................#..",
    "#....#....##...######....####....###.#####...##.#....#......##.##..#####....###.....#...####...##..##.....##.##...##......#...........##........#.............#####....#...##......................####....##..#....#...##..##...........##...##.",
    "#....#....##....##.##....####....###..##.##..##.#....#.....##..##.....####.####....##..##..##..##..##....##..##...##.....##....##..##..##......##....##...##..##..#....##..##...........##....##..##..##...##..#....#...##..##...##..##..##...##.",
    "#....#...##.......##..............##..##.##..##.#....#.....######.....####.##.##...###.##..##..##..##....######...###.#..###..##...##..##......###...##...##...####....##..##.....#.....##....##..##..##...##..#....#...##..##..##...##..##...##.",
    "#....#...##....#####..............##.###.#####..#....#......############...#####....#############..##.....##############..##############........#############################....##.....#####################..#....#....##.####################.",
    "######...#.....####................####...###...######..........######.....#####...#####.#######...##.........########...######.###.####.......######.####.#####.######.####.....##.....######.####.########...######...##...####.###.###.#####..",
    ".............................................................................##...###...................................###...................###................................###....##.............................###.......................",
    "..........................................................................#####..###...................................###...................###....#.#..#.#......................#######....#.#.........#..#.........###...................#..#.",
    "...........................................................................##....#.....................................#.....................#......#.#..#.#.......................#####.....#.#.........####.........#.....................####."
};

static const int AR_SYS_WEBH_W = 219, AR_SYS_WEBH_H = 17;
static const char* AR_SYS_WEBH_ROWS[17] = {
    "...............................................................................................................##..........................................................................................................",
    "...............................................................................................................#...........................................................................................................",
    ".........................................#.#...................................#...............................###.........................................................................................................",
    ".......##..##.................##.##......#.##..................##.............##...##..............##........................##....................#............##......######..###........##............................##",
    ".......##..##.................##.##............................##..................##...#.#........##...........##...........##..........#.........#............##......#....#.#####.......##..........#............##...##",
    ".......##..##.................##.##........#...................##.............##...##...#.#........##...........##...........##..........##.......#.#......#..#.##......#....#.#...##.......#..........##...........##...##",
    ".......##..##.................##.##........##..................##............####..##..............##...........##...........##...................#.#......####.##......#....#.....##.......#............................##",
    ".......##..##........###......##.##......####...###............##............##.##.##...###....#...##...........##...........##.........####....................##......#....#....##........##.###....####..........###..##",
    ".......##..##..###...#####....##.##.....##.##...#####....###...##.....#......#####.##..#####...##..##......###..##...........##........#####...........##...#...##......#....#...###........#######..#####........######.##",
    ".......##..##.#####.....####..##.##....##..##......####.#####..##....##......#####.##..##.##...##..##.....####..##...........##...##...##..#...##..##..##...##..##......#....#...##.........###..##..##..#...##..###..##.##",
    ".##....##..##.##.##.....####..##.##....######......####.##.##..##....###.......###.##..##.##...##..##.....##.##.##.....#.....##...##....####..##...##..##...##..##......#....#..##..........##...##...####...##.###...##.##",
    "##.....##..##.##################.##.....#############...#########.....###########..##############..##.....#####.##....##.....#####################################......#....#.######....###############################.##",
    "##.....##..##.##########..#####..##.........#######.....########.......#########....############...##.....#####.##....##.....#####.######.#####.###.###.####.####.......#############....##############.######.#######...##",
    "###...##........##........................................##.......................................##.......##........###...###............................................................................................",
    ".#######.....#####.....#...............................#####.................................#..#..#.....#####.........#######...#.#.......................................................................................",
    "...###........##.......#................................##...................................####..##.....##............#####....#.#.......................................................................................",
    "..........................................................................................................................................................................................................................."
};

static const int AR_NO_FILES_W = 198, AR_NO_FILES_H = 20;
static const char* AR_NO_FILES_ROWS[20] = {
    "..............................................................................................##......................................................................................................",
    ".............................................................................................##.......................................................................................................",
    ".............................................................................................###......................................................................................................",
    ".............................................................................................##.......................................................................................................",
    ".##........................................##............###...........................................................##...........###...........................................................##..",
    ".##........................................##............###..................................##.......................##.....##....###............................................####...........##..",
    ".##........................................##............###..................................##.......................##.....##....###............................................#.##...........###.",
    ".##....##.....#.................####.......##............###..................................##...........####........##...........###......................................................###..###.",
    ".##....##....###................##.#.......##.....##.....###..................................##...........##.#........##.....###...###...................##.........................#.......####.##..",
    ".##..........#####.....................##..##.....##.....###..####..........###...............##..................##...##....#####..###......###..........##.....####...............##.........#####..",
    ".###........#######........##..........##..##.....###.....##..#######......#####.......####...##......##..........##...###..###.##...##.....#####.........###....#######....####....###.........####..",
    ".###...##...##.#####.......##..........###.##......##.....##......#####...###.##......######..##......##..........###..###..##..###..##....###.##..........##........#####.######...###..........###..",
    ".###...##...##.##.##.......##..........###.##......###....##.......####...##..###.....##..##..##......##..........###..###..###.##...##....##..###.........###........####.##..##...###.........#####.",
    ".###..####..#####.###......###........###..##......###...####...######...###..##......##..##..##......###........###...###..######..####..###..##..........###.....#####...##..##...###.......###..##.",
    "..##################.......##############..###.#################################......######..##......##############....#########################......###############.....###########........#######.",
    "..#####..#####.#####.........##########....###.#####.#####.######....#####.####........#####..###.......##########......#############.#####.####.......#####.#######........#########.........######..",
    ".........................................................................................###..................................................................................###.....................",
    "......................................................................................#####................................................................................#####......................",
    ".................................................................##...................####..........................................................................##.....####.......................",
    ".................................................................#..................................................................................................##................................"
};

static const int AR_NO_SAVES_W = 221, AR_NO_SAVES_H = 21;
static const char* AR_NO_SAVES_ROWS[21] = {
    ".............................................................................................................................................................................................................................",
    "..........................................................................##.##..............................................................................................................................................",
    ".................##........................................###..###.......##.##.........###.........##..........................##..........##...........................................................................##..",
    ".................##........................##..............###..###.....................###.........##..........................##..........##.......................##...................................####...........##..",
    ".................##................###.....##..............###..###..........##.........###.........##..........................##...................................##...................................#.##...........###.",
    "......####.......##....##...........#...............##.##..###..###..........##.........###.........##..........##.##...........##..................................................................................###..###.",
    "......##.#.......##....##...........................##.##..###..###........####.........###.........##..........##.##...........##.......####....................................##.........................#.......####.##..",
    ".............##..##...........##..........####.............###..###......######.........###.#####...##................####......##.......#######.................#...###.........##.....####...............##.........#####..",
    ".##..........##..###..........###...##....#######...........##...##......###.##.........##########..###...............#######...##...........#####..............##....##.........###....#######....####....###.........####..",
    ".##..........###.###...##.....###...##........#####..###....##...##.....###..##....###...####...##..###...###....###......#####.##...........#####....##...###..##....##..........##........#####.######...###..........###..",
    ".##..........###.###...##.....###...##.........####..###....##...##.....#######....###...###....##..###...###....###.......####.##.........######.....##...##...###...##..........###........####.##..##...###.........#####.",
    ".###........###..###..####....###...###.....######..####...####.###......#######..####..###...####..###..####...####....#####...##........###..###...####.####..###...##..........###.....#####...##..##...###.......###..##.",
    ".##############...##############....###############################.......#######################....######################.....###......###....########################......###############.....###########........#######.",
    "...##########.....#####..######.....#########....#####.#####.#####............######.##########......######.######.######.......###......##......######.####.####.#####.......#####.#######........#########.........######..",
    "...................................###..................................................................................................###..........................................................###.....................",
    ".................................####...................................................................................................###.......................................................#####......................",
    "............................##.#####..............................................####...................####...........................###................................................##.....####.......................",
    "............................##.###................................................##.#...................##.#............................###.....#.........................................##................................",
    ".........................................................................................................................................#########...........................................................................",
    "...........................................................................................................................................#######...........................................................................",
    "............................................................................................................................................................................................................................."
};

static const int AR_FT_HOME_W = 422, AR_FT_HOME_H = 17;
static const char* AR_FT_HOME_ROWS[17] = {
    "................................................................................................................................#..................................................................................................................................#..........................................#.#....................................####...............................................................#.............",
    "..................................######..######.######..######..######..######..######.........................................#.......######....#....................##.........##..##........#..........................######...###............................#..........................................#.##...............##...............................#.........##..........................................#.......######",
    ".......................#..........#....#..#....#.#....#..#....#..#....#..#....#..#....#.................................................#....#..###....................##.....##..##..##.......##...................#......#....#..#####..........................#.#............................................................##............#......##..........##........##...##.............................................#....#",
    "......................##..........#....#..#....#.#....#..#....#..#....#..#....#..#....#........................................##.......#....#.####....................##...####..##..##............................##.....#....#.....###.........................#.#...........................................#................##...........##......##.........#.#........##...###.............................#..#..##.......#....#",
    ".###..............................#....#..#....#.#....#..#....#..#....#..#....#..#....#.......................................####......#....#.####....................##.####....##..##.....###...........................#....#.....##........................................................................##...............##...................##.........####.......##..####...................###.......####.####......#....#",
    ".#####................###.........#....#..#....#.#....#..#....#..#....#..#....#..#....#.........................###..###......##.##.....#....#...##....................##.###.....##..##.....#####..................##.....#....#...####...............##..........#.......####...##..........##..............####.........####..##...........###.....##....................##..........##.............#####..........##.##.....#....#",
    "....####...###....#...#####.......#....#..#....#.#....#..#....#..#....#..#....#..#....#.......................######.#####....##.##.....#....#...##....................##..###....##..##........####...........##...##.....#....#...####.............#####.........##.....######..##....#....####............##.##........#####..##.......#...#####...##.....#..............##...#.....####...............####....#...##.##.....#....#",
    "...#####..####...##......####.....#....#..#....#.#....#..#....#..#....#..#....#..#....#..................##..###..##....####..#####.....#....#...##....................##...###...##..##.......#####...##..##..##...##.....#....#.....###...........###.##....##...##.....##..##..##...##....##.##..........##..##....##..##..#..##......##......####.##....##.........##...##...##....##.##.............#####....##..#####.....#....#",
    "..###.....##.##..###.....####.....#....#..#....#.#....#..#....#..#....#..#....#..#....#............#.....##.###...##....####...####.....#....#...##..............#.....##....##...##..##......###.##..##...##..##....#.....#....#......##...........###..##...##...##......####....#...###..##..##..........######...###...####..##......###.....####.##....###.......###...##...##...##..##............###.##....##...####.....#....#",
    ".##.......#####...#########.......#....#..#....#.#....#..#....#..#....#..#....#..#....#...........##.....#########################......#....#...##.............##.....#############..##.....###..####################.....#....#.#######..........##################......#########....##########...........######################.......#########...##.....###############################...........###..##############......#....#",
    "###.......#####..########.........######..######.######..######..######..######..######...........##.....###############..#######.......######...##.............##.....#######.####...##....###....####.###.###.#####......######..#####...........##.########.#####......#########....##########................#####.#####.#####.......########.....##......########...####.###.#########...........###....#####.######.......######",
    "##..##......##..###...............................................................................###....##.....................................................###...###...................##.....................................................##....................###..........###...............................................###...........................................................##..............................",
    "##...#...#####.###.................................................................................#######.......................................................#######....................##.....................................................##........#.#.........##.......#..###..............................#................###............................................................##..............................",
    "###.......##...#....................................................................................#####.........................................................#####.....................###....................................................##........#.#.........##.......#..#................................#................#..............................................................###.............................",
    ".#######.....................................................................................................................................................................................#######................................................##....................######.......................................................................................................................#######........................",
    "..######......................................................................................................................................................................................######................................................##.....................#####........................................................................................................................######........................",
    "......................................................................................................................................................................................................................................................................................................................................................................................................................................"
};

static const int AR_FT_LIST_W = 399, AR_FT_LIST_H = 18;
static const char* AR_FT_LIST_ROWS[18] = {
    "...........................................................................................................................................................##..................................................................................................................................................................................................................................................",
    "...........................................................................................................................................................#...................................................................................................................................................................................................................................................",
    "...................................................#.#.........................................................................#.#.........................###.................................................................................................................................................................................................................................................",
    "................................######.............#.##..............##.........................................##.............#.##.....................................##......................................##..................................##....######...###.................#...............................#.........##................................##...................#................######",
    "................................#....#...........................#...##....#....................................##...................#...........#.#........##..........##......................................##..................................##....#....#..#####...............##...................#...........##........##....##..........................##.........#.........#.......##.#.....#....#",
    "................................#....#...............#...........#...##...##....................................##...............#...##..........#.#........##..........##......................................##................#..#..............##....#....#..#...##...................................##.........#.#........##....###.........................##.........##.......#.#.......#.#.....#....#",
    "..###...........................#....#...............##..............##.........................................##...............##.........................##..........##...............................###....##................####..............##....#....#......##............###...............................####.......##...####.........................##..................#.#...............#....#",
    ".####..........###..............#....#.............####.........###..##...###.............................##....##.............####..##..........###....#...##..........##.................#............####....##..###........................##...##....#....#.....##.............#####..................##....................##..........##....................##........####.................#......#....#",
    ".##......###...#####....##......#....#............##.##........#####.##...#####....................##....####...##............##.##..##....###..#####...##..##......##..##...........##....##...........##......##..#####.....#....#...........##...##....#....#....###................####...........##...##.....#..............##....#....####...................##.......#####...........##....##.....#....#",
    ".##..#..#####.....####..##......#....#...........##..##...##...##.##.##......####..........##..##..##...##..##..##...........##..##..##...#####.##.##...##..##......##..##...##..##..##....##...........##..#...##.....####..##....##...##..##..##..##....#....#....##................#####...##..##..##...##....##.........##...##....##...##.##..................##...##..##..#...##..##..##....##.....#....#",
    ".#####..##.##.....####..##......#....#...........######...##...##.##.##......####....#.....##..##..##...##..##..##...........######...#...##.##.##.##...##..##......##..##..##...##..##....##...........#####...##.....####..###...##..##...##..##..##....#....#...##................###.##..##...##..##....#....###.......###...##....##..##..##............#.....##...##...####..##...##..##....##.....#....#",
    ".####...############.....##.....#....#............#############################.....##.....#######################............#########...################..##.......##.#####################...........####....#########.....###################...##....#....#..######............###..####################.....###############################...........##.....#################################.....#....#",
    ".##.....##########......##......######................####.###########.######.......##.....#########.####.#######.................####....###############...##......##...####.###.###.######............##.......######......######.####.###.####...##....######.#######...........###....####.###.###.#####.......########...####.####.########............##.....#####.#####.#####.###.###.######......######",
    "##........##...........###..........................................................###....##...............................................##.....................###.................................##...................###....................................................##.......................................................................###...###..........................................",
    "##.....#####.....#....###................................#.#.........................#######.............................................#####........#..#........###....................#..#..........##.............#....###.....................................................##........................................................................#######...#.#.....................................",
    "###....###.......##...#..................................#.#..........................#####...............................................##..........####........#......................####..........###............##...#.......................................................###........................................................................#####....#.#.....................................",
    ".#######................................................................................................................................................................................................#######.....................................................................#######....................................................................................................................",
    "..######.................................................................................................................................................................................................######......................................................................######...................................................................................................................."
};

static const int AR_FT_PICK_W = 265, AR_FT_PICK_H = 16;
static const char* AR_FT_PICK_ROWS[16] = {
    "...........................................................................................................................................................................................................................................................#.............",
    ".......##.........##..##.....######..######..######...###...######..######..######.######..######............######...........##....................................................................................##.............######..................#.......######",
    ".......##....#....##..##.....#....#..#....#..#....#..#####..#....#..#....#..#....#.#....#..#....#............#....#...........##...................##.#.............................................................##.......##.#..#....#..........................#....#",
    ".......##....##...##..##.....#....#..#....#..#....#..##.###.#....#..#....#..#....#.#....#..#....#............#....#...........##....................#.#.............................................#.#.............##........#.#..#....#...........#..#..##.......#....#",
    ".......##.........##..##.....#....#..#....#..#....#..##..##.#....#..#....#..#....#.#....#..#....#............#....#...........##....................................................................#.##............##.............#....#..###......####.####......#....#",
    "..##...##...####..##..##.....#....#..#....#..#....#.##...##.#....#..#....#..#....#.#....#..#....#............#....#...........##....#....##..........#.......####..##..........##...................................##..###....#...#....#..#####.........##.##.....#....#",
    ".###...##..#####..##..##.....#....#..#....#..#....#.##...##.#....#..#....#..#....#.#....#..#....#............#....#...........##....##...###.........##.....######.##....#....####..................###.............########...##..#....#.....####...#...##.##.....#....#",
    ".##....##..##..#..##..##.....#....#..#....#..#....#..##..##.#....#..#....#..#....#.#....#..#....#............#....#...........##....##....##....##...##.....##..##.##...##....##.##................#####...##...##..####..##...##..#....#....#####...##..#####.....#....#",
    ".##.#..##...####..##..##.....#....#..#....#..#....#..##..##.#....#..#....#..#....#.#....#..#....#............#....#.....#.....##....##....##...###...##......####...#...###..##..##................##.##...##..###..###...##...##..#....#...###.##...##...####.....#....#",
    ".#####.#############..##.....#....#..#....#..#....#..#####..#....#..#....#..#....#.#....#..#....#............#....#....##.....########.################......########....##########............##..##############################..#....#..###..#############......#....#",
    "####....#####.#####...##.....######..######..######...###...######..######..######.######..######............######....##.....#######..#########.#####......########....##########............##....#######.####.###############...######.###....####.######.......######",
    "......................##...............................................................................................###...###...........................###.........###....................##......##..................................##.............................",
    "......................#.................................................................................................#######...#..#..........#..........##......#..###......................##....##...#.#...#.........................##.............................",
    "......................##.................................................................................................#####....####..........#..........##......#..#........................########...#.#...#.........................###............................",
    "............................................................................................................................................................######...............................####......................................#######.......................",
    ".............................................................................................................................................................#####..........................................................................######......................."
};

static const int AR_FT_PKG_W = 342, AR_FT_PKG_H = 16;
static const char* AR_FT_PKG_ROWS[16] = {
    "...................................................................................................................................................................................................................................................................#.#................................................................................",
    "................................######..######..######..###....######..######..######.######..######............######......................................................##...............................##..##..........#.........##..........................#.##........................##..##...........................................######",
    "................................#....#..#....#..#....#.#####...#....#..#....#..#....#.#....#..#....#............#....#......................................................##..................#............##..##..........##........##...##.................................................##..##...............................##.##.#.....#....#",
    "................................#....#..#....#..#....#.##.###..#....#..#....#..#....#.#....#..#....#............#....#............................................#.#.......##...#........#....##.......#..#.##..##.........#.#........##...###......................#...........#.............##..##.........#.#...................###.#.#.....#....#",
    "..###...........................#....#..#....#..#....#.##..##..#....#..#....#..#....#.#....#..#....#............#....#............................................#.#.......##...#........##............####.##..##.........####.......##..####......................##..........##............##..##.........#.##.................####.........#....#",
    ".####..........###..............#....#..#....#..#....###...##..#....#..#....#..#....#.#....#..#....#............#....#......####...##..........##.......................#...##........#........###...........##..##....................##.........##...............####....##.........###......##..##....................................#......#....#",
    ".##......###...#####....##......#....#..#....#..#....###...##..#....#..#....#..#....#.#....#..#....#............#....#.....######..##....#....####............#.........#...##........##...#...#####.....#...##..##.....#..............##...#....####.............##.##...####....#...#####....##..##.....#.........................#....##.....#....#",
    ".##..#..#####.....####..##......#....#..#....#..#....#.##..##..#....#..#....#..#....#.#....#..#....#............#....#.....##..##..##...##....##.##..........##.........##..##...##...##..##......####...##..##..##....##.........##...##...##...##.##...........##..##...##.##..##......####..##..##....##.........##...##....##...##...##.....#....#",
    ".#####..##.##.....####..##......#....#..#....#..#....#.##..##..#....#..#....#..#....#.#....#..#....#............#....#......####....#...###..##..##..........###.......###..##..###...##..###.....####...##..##..##....###.......###...##...##..##..##...........######..##..##..###.....####..##..##....###.......###...##...###...##...##.....#....#",
    ".####...############.....##.....#....#..#....#..#....#.#####...#....#..#....#..#....#.#....#..#....#............#....#......#########....##########...........###########...############...####################..##.....##############################............#############...###############..##.....#################################.....#....#",
    ".##.....##########......##......######..######..######..###....######..######..######.######..######............######.....#########....##########.............#########.....####.#####...########..#####.####...##......########...####.###.########.................########...########..#####...##......########...###.#####.####.#####......######",
    "##........##...........###................................................................................................###..........###...............................................###....................................................................................###...................................................................",
    "##.....#####.....#....###.................................................................................................##.......#..###...........................................#..####....................................................................................###......................................#.#....#......................",
    "###....###.......##...#...................................................................................................##.......#..#.............................................#####......................................................................................#........................................#.#....#......................",
    ".#######...................................................................................................................######.....................................................................................................................................................................................................................",
    "..######....................................................................................................................#####....................................................................................................................................................................................................................."
};

static const int AR_FT_SAVE_W = 350, AR_FT_SAVE_H = 16;
static const char* AR_FT_SAVE_ROWS[16] = {
    "....................................................................................................................................................................................................................................#.........................................................................................................................",
    "................................######.................................##..##.....######.....#..................##........................##..##...........##......................................................................##....#......................#.........##.................................##..................................##.....######",
    "................................#....#.................................##..##.....#....#...###..................##........................##..##...........##..................##.#......................................................##.....................##........##....##...........................##..................................##.....#....#",
    "................................#....#....................#............##..##.....#....#..####..................##........................##..##...........##...................#.#................................................##..........................#.#........##....###..........................##................#..#..............##.....#....#",
    "..###...........................#....#....................##...........##..##.....#....#..####..................##........................##..##...........##.....................................................................####.........................####.......##...####....................###...##................####..............##.....#....#",
    ".####..........###..............#....#.............###........###......##..##.....#....#....##..................##..................##....##..##...........##...#.....##.........#.......####...##.........##.....................##.##...##....###.......................##..........##..............####...##..###.........................##..##.....#....#",
    ".##......###...#####....##......#....#............#####....#..#####....##..##.....#....#....##..............##..##............##...####...##..##...........##...##....###........##.....######..##....#...####.............#......#####...###...#####......#..............##....#....####.............##.....##..#####.....#....#............##..##.....#....#",
    ".##..#..#####.....####..##......#....#................##..##.....####..##..##.....#....#....##..............##..##....##..##..##..##..##..##..##...........##...##.....##...##...##.....##..##..##...##...##.##...........##......#####....##......####...##.........##...##....##...##.##............##..#..##.....####..##....##....##..##..##.##.....#....#",
    ".#####..##.##.....####..##......#....#.............#####..###....####..##..##.....#....#....##..............##..##...##...##..##..##..##..##..##.....#.....##...##.....##..###...##......####....#...###.##..##...........###.......###....##......####...###.......###...##....##..##..##............#####..##.....####..###...##...##...##..##.##.....#....#",
    ".####...############.....##.....#....#............######...##############..##.....#....#....##...............##.############################..##....##.....#######..###############......#########....#########............###########..#############......###############################............####...#########.....####################..##.....#....#",
    ".##.....##########......##......######...........###......#######..#####...##.....######....##..............##...#####.###.###.####.#######...##....##.....######...########.#####......#########....#########..............#########...###########.........########...####.####.########.............##......######......######.#####.###.####..##.....######",
    "##........##...........###.......................##......###...............................................###......................................###...###..........................###..........###..............................................................................................##..................###..................................",
    "##.....#####.....#....###........................##.....###...............................................###........................................#######..#..#..........#..........##.......#..###...............................................................................................##............#....###...................................",
    "###....###.......##...#..........................##.....#.................................................#...........................................#####...####..........#..........##.......#..#.................................................................................................###...........##...#.....................................",
    ".#######..........................................##....................................................................................................................................######........................................................................................................#######.................................................",
    "..######..........................................#......................................................................................................................................#####.........................................................................................................######................................................."
};

static const int AR_FT_SYS_W = 419, AR_FT_SYS_H = 17;
static const char* AR_FT_SYS_ROWS[17] = {
    ".................................................................#..............................................................................................................................................#.#...........................................................................................................#.#..................................................................................................",
    "................................######...........................#...............................................##.........##..##........#...............................#.........##..........................#.##..........##..##..##.....######...###...........................................######...###..............#.##..............................................................######.......##....................",
    "................................#....#..........................#.#..............................................##.....##..##..##.......##...................#...........##........##...##..............................#....##..##..##.....#....#..#####..........................................#....#..#####...............................................................................#....#.......##....................",
    "................................#....#..........................#.#..............................................##...####..##..##............................##.........#.#........##...###......................#......##...##..##..##.....#....#..#...##.........................................#....#..#...##..............#...............................................................#....#.......##....................",
    "..###...........................#....#...........................................................................##.####....##..##.....###...............................####.......##..####......................##..........##..##..##.....#....#......##.........................................#....#......##..............##.....................................#........................#....#.......##....................",
    ".####..........###..............#....#...............##..........#.......####..##..........##....................##.###.....##..##.....#####..................##....................##..........##..............####....####..##..##..##.....#....#.....##............................#.............#....#.....##.............####..###....................##..........#..............##.....#..#....#.......##.................#..",
    ".##......###...#####....##......#....#.............#####.........##.....######.##....#....####...................##..###....##..##........####...........##...##.....#..............##...#.....####............##.##...#####..##..##..##.....#....#....###............#...............##...###......#....#....###............##.##..#####.....###....#....####.......................####....##.#....#...##..##............##...##.",
    ".##..#..#####.....####..##......#....#............###.##....##...##.....##..##.##...##....##.##..................##...###...##..##.......#####...##..##..##...##....##.........##...##...##....##.##..........##..##...##..#..##..##..##.....#....#....##............##.........##....##..####......#....#....##............##..##.....####..####...##....##.##...........##...##...##..##...##.#....#...##..##....##..##..##...##.",
    ".#####..##.##.....####..##......#....#............###..##...##...##......####...#...###..##..##............#.....##....##...##..##......###.##..##...##..##....#....###.......###...##...##...##..##..........######....####..##..##..##.....#....#...##.............###.......###....##..##.##.....#....#...##.............######.....####..##.##..###..##..##.....#.....##...##...##..##...##.#....#...##..##...##...##..##...##.",
    ".####...############.....##.....#....#...........##################......########....##########...........##.....#############..##.....###..####################.....###############################...........#####################..##.....#....#..######...........##################..#####.....#....#..######...........############....#####...##########....##.....#####################.#....#....##.#####################.",
    ".##.....##########......##......######...........##.########.#####......########....##########............##.....#######.####...##....###....####.###.###.#####.......########...####.###.#########................######.#####.###...##.....######.#######............########...#####...#####.....######.#######...............######......#####..##########.....##.....#####.#####.########..######...##...#####.###.###.#####..",
    "##........##...........###.......................##....................###.........###....................###...###...................##....................................................................................................................................................##.................................................##..###.............###....##............................###........................",
    "##.....#####.....#....###........................##........#.#.........##......#..###......................#######....................##...................................................................................................................................#........#..#.#####..............................................#####.###...............#######...#.#..........#..#........###....................#..#.",
    "###....###.......##...#..........................##........#.#.........##......#..#.........................#####.....................###..................................................................................................................................#........####..##.................................................##...#..................#####....#.#..........####........#......................####.",
    ".#######..........................................##....................######.........................................................#######.....................................................................................................................................................................................................................................................................................",
    "..######..........................................##.....................#####..........................................................######.....................................................................................................................................................................................................................................................................................",
    "..................................................................................................................................................................................................................................................................................................................................................................................................................................."
};

static void drawArBitmap(const char* const* rows, int w, int h, int x, int y, int scale, uint8_t r, uint8_t g, uint8_t b) {
    SDL_SetRenderDrawColor(g_renderer, r, g, b, 255);
    for (int row = 0; row < h; row++) {
        const char* s = rows[row];
        for (int col = 0; col < w; col++) {
            if (s[col] == '#') {
                SDL_Rect px = {x + col * scale, y + row * scale, scale, scale};
                SDL_RenderFillRect(g_renderer, &px);
            }
        }
    }
}

static void renderHome() {
    refreshSystemStats(false);
    const Theme& t = T();
    renderHeader(g_langAr ? "" : "YOUR CONSOLE COMPANION");
    if (g_langAr) drawArBitmap(AR_HOME_SUB_ROWS, AR_HOME_SUB_W, AR_HOME_SUB_H, 60, 86, 2, t.accR, t.accG, t.accB);
    if (g_langAr) drawArBitmap(AR_WELCOME_ROWS, AR_WELCOME_W, AR_WELCOME_H, 60, 162, 2, t.accR, t.accG, t.accB); else drawText("WELCOME BACK", 60, 168, 3, t.accR, t.accG, t.accB);
    if (g_langAr) drawArBitmap(AR_HERO_ROWS, AR_HERO_W, AR_HERO_H, 60, 206, 2, 240, 245, 255); else drawText("YOUR GAMES. YOUR SPACE.", 60, 212, 6, 240, 245, 255);

    const char* tags[4]   = {"01 LIBRARY", "02 FAVORITES", "03 PKG & SAVES", "04 SYSTEM"};
    const char* titlesEn[4] = {"GAMES", "FAVORITES", "PKG/SAVES", "SYSTEM"};
    const char* titlesAr[4] = {"الالعاب", "المفضلة", "حزم وتخزين", "النظام"};
    const char** titles = g_langAr ? titlesAr : titlesEn;
    const char* descs[4]  = {"LAUNCH, ICONS, PIC1", "YOUR STARRED TITLES", "INSTALL PKG & MANAGE", "TEMP, HDD, FW & DS4"};
    int cardW = 420, cardH = 290, gap = 40, startX = 60, startY = 315;
    for (int i = 0; i < 4; i++) {
        int cx = startX + i * (cardW + gap);
        bool sel = (g_homeIndex == i);
        drawRect(cx, startY, cardW, cardH, sel ? t.selR : t.cardR, sel ? t.selG : t.cardG, sel ? t.selB : t.cardB);
        drawBorder(cx, startY, cardW, cardH, sel ? t.accR : t.brdR, sel ? t.accG : t.brdG, sel ? t.accB : t.brdB);
        if (sel) drawRect(cx, startY, cardW, 8, t.accR, t.accG, t.accB);
        drawText(tags[i], cx + 28, startY + 34, 2, t.accR, t.accG, t.accB);
        if (g_langAr) {
            const char* const* spr[4] = {AR_GAMES_ROWS, AR_FAVS_ROWS, AR_PKG_ROWS, AR_SYS_ROWS};
            const int sw[4] = {AR_GAMES_W, AR_FAVS_W, AR_PKG_W, AR_SYS_W};
            const int sh[4] = {AR_GAMES_H, AR_FAVS_H, AR_PKG_H, AR_SYS_H};
            int sc = (sw[i] > 80) ? 3 : 4;
            int sx = cx + (cardW - sw[i] * sc) / 2;
            int sy = startY + 88 + (90 - sh[i] * sc) / 2;
            drawArBitmap(spr[i], sw[i], sh[i], sx, sy, sc, 240, 245, 255);
        } else {
            drawText(titles[i], cx + 28, startY + 95, 4, 245, 248, 255);
        }
        if (g_langAr) {
            const char* const* ds[4] = {AR_DESC_1_ROWS, AR_DESC_2_ROWS, AR_DESC_3_ROWS, AR_DESC_4_ROWS};
            const int dw[4] = {AR_DESC_1_W, AR_DESC_2_W, AR_DESC_3_W, AR_DESC_4_W};
            const int dh[4] = {AR_DESC_1_H, AR_DESC_2_H, AR_DESC_3_H, AR_DESC_4_H};
            drawArBitmap(ds[i], dw[i], dh[i], cx + (cardW - dw[i] * 2) / 2, startY + 212, 2, 190, 210, 235);
        } else drawText(descs[i], cx + 28, startY + 175, 2, 180, 200, 225);
    }

    // Resume Last Game Bar
    drawRect(60, 648, SCREEN_W - 120, 108, t.cardR, t.cardG, t.cardB);
    drawBorder(60, 648, SCREEN_W - 120, 108, t.accR, t.accG, t.accB);
    if (g_lastPlayedId[0] != '\0') {
        int idx = findGameIndex(g_lastPlayedId);
        char lastBuf[160];
        snprintf(lastBuf, sizeof(lastBuf), "RESUME LAST GAME: %s (%s)", (idx >= 0) ? g_games[idx].title : g_lastPlayedId, g_lastPlayedId);
        drawTextClipped(lastBuf, 95, 676, 3, 62, 245, 248, 255);
        if (g_langAr) drawArBitmap(AR_RESUME_HINT_ROWS, AR_RESUME_HINT_W, AR_RESUME_HINT_H, 95, 714, 2, t.accR, t.accG, t.accB); else drawText("PRESS TRIANGLE ON HOME TO LAUNCH IMMEDIATELY", 95, 718, 2, t.accR, t.accG, t.accB);
    } else {
        if (g_langAr) drawArBitmap(AR_RESUME_NONE_ROWS, AR_RESUME_NONE_W, AR_RESUME_NONE_H, 95, 686, 2, 175, 195, 220); else drawText("RESUME LAST GAME: NONE YET", 95, 690, 3, 175, 195, 220);
    }

    // Quick status bar
    drawRect(60, 784, SCREEN_W - 120, 128, t.hdrR, t.hdrG, t.hdrB);
    drawBorder(60, 784, SCREEN_W - 120, 128, t.brdR, t.brdG, t.brdB);
    char st1[96], st2[96], st3[96];
    snprintf(st1, sizeof(st1), "UNJAIL: %s  FW: %s", g_unjailStatus == 0 ? "OK" : "FAIL", g_fwVersion);
    if (g_cpuTempC > 0) snprintf(st2, sizeof(st2), "CPU: %dC  GAMES: %d", g_cpuTempC, g_gameCount);
    else snprintf(st2, sizeof(st2), "GAMES: %d  ICONS: %d", g_gameCount, g_iconsFoundCount);
    if (g_hddValid) snprintf(st3, sizeof(st3), "HDD FREE: %llu / %llu GB", (unsigned long long)g_hddFreeGB, (unsigned long long)g_hddTotalGB);
    else snprintf(st3, sizeof(st3), "USB0: %s", g_usbValid ? "MOUNTED" : "NONE");
    drawText(st1, 95, 834, 3, g_unjailStatus == 0 ? 80 : 255, g_unjailStatus == 0 ? 245 : 120, g_unjailStatus == 0 ? 170 : 120);
    drawText(st2, 660, 834, 3, 220, 235, 250);
    drawText(st3, 1270, 834, 3, 120, 245, 185);
    char webBuf[96];
    if (g_webRunning && strcmp(g_ps4IpStr, "0.0.0.0") != 0) snprintf(webBuf, sizeof(webBuf), "WEB PANEL: http://%s:%d  |  FAN: %dC", g_ps4IpStr, WEB_PORT, g_fanTargetC);
    else if (g_webRunning) snprintf(webBuf, sizeof(webBuf), "WEB PANEL: PORT %d (NO IP)  |  FAN: %dC", WEB_PORT, g_fanTargetC);
    else snprintf(webBuf, sizeof(webBuf), "WEB: PRESS L2 IN SYS INFO  |  FAN: %dC", g_fanTargetC);
    drawText(webBuf, 95, 878, 2, t.accR, t.accG, t.accB);

    if (g_langAr) { renderFooter(""); drawArBitmap(AR_FT_HOME_ROWS, AR_FT_HOME_W, AR_FT_HOME_H, (SCREEN_W - AR_FT_HOME_W * 2) / 2, SCREEN_H - 52, 2, 220, 235, 250); } else renderFooter("X OPEN   TRI RESUME LAST   SQ THEME   R3 BACKUP ALL   R1 RESCAN   OPTIONS EXIT");
}

static void renderListScreen(bool onlyFavs) {
    const Theme& t = T();
    char sub[128];
    snprintf(sub, sizeof(sub), "%s | SORT: %s | FILTER: %s", onlyFavs ? "FAVORITES" : "GAME LIBRARY", sortModeName(), filterModeName());
    renderHeader(sub);

    int indices[MAX_GAMES];
    int total = buildFilteredIndices(indices, MAX_GAMES, onlyFavs);
    if (g_listIndex >= total) g_listIndex = total > 0 ? total - 1 : 0;
    if (g_listIndex < 0) g_listIndex = 0;
    int visibleRows = 9;
    if (g_listIndex < g_scrollOffset) g_scrollOffset = g_listIndex;
    if (g_listIndex >= g_scrollOffset + visibleRows) g_scrollOffset = g_listIndex - visibleRows + 1;

    int lx = 60, ly = 155, lw = 1130, lh = 810, rx = 1220, ry = 155, rw = 640, rh = 810;
    drawRect(lx, ly, lw, lh, t.hdrR, t.hdrG, t.hdrB); drawBorder(lx, ly, lw, lh, t.brdR, t.brdG, t.brdB);
    drawRect(rx, ry, rw, rh, t.hdrR, t.hdrG, t.hdrB);

    if (total == 0) {
        drawBorder(rx, ry, rw, rh, t.brdR, t.brdG, t.brdB);
        drawText(onlyFavs ? "NO FAVORITE GAMES MATCH" : "NO GAMES MATCH FILTER", lx + 40, ly + 80, 4, 255, 165, 110);
        if (g_langAr) drawArBitmap(AR_EMPTY_LIST_ROWS, AR_EMPTY_LIST_W, AR_EMPTY_LIST_H, lx + 40, ly + 146, 2, 180, 205, 235); else drawText("PRESS L3 TO CHANGE FILTER OR R1 TO RESCAN", lx + 40, ly + 150, 2, 180, 205, 235);
    } else {
        int rowH = 82;
        for (int i = 0; i < visibleRows; i++) {
            int pos = g_scrollOffset + i;
            if (pos >= total) break;
            const GameEntry* ge = &g_games[indices[pos]];
            bool sel = (pos == g_listIndex);
            int ryRow = ly + 22 + i * rowH;
            drawRect(lx + 18, ryRow, lw - 36, rowH - 8, sel ? t.selR : t.cardR, sel ? t.selG : t.cardG, sel ? t.selB : t.cardB);
            if (sel) drawRect(lx + 18, ryRow, 8, rowH - 8, t.accR, t.accG, t.accB);
            char label[128]; snprintf(label, sizeof(label), "%s%s", ge->isFavorite ? "* " : "", ge->title);
            drawTextClipped(label, lx + 42, ryRow + 14, 3, 38, 245, 248, 255);
            char subLine[64]; snprintf(subLine, sizeof(subLine), "%s [%s]", ge->titleId, ge->isExternal ? "EXT" : "INT");
            drawText(subLine, lx + 42, ryRow + 48, 2, t.accR, t.accG, t.accB);
            drawText(ge->version, lx + 960, ryRow + 28, 3, 120, 245, 185);
        }

        GameEntry* selGe = &g_games[indices[g_listIndex]];
        SDL_Texture* pic = getPicTextureForGame(selGe);
        if (pic) {
            SDL_Rect bgDst = {rx + 2, ry + 2, rw - 4, rh - 4};
            SDL_RenderCopy(g_renderer, pic, nullptr, &bgDst);
            drawRect(rx + 2, ry + 2, rw - 4, rh - 4, t.bgR, t.bgG, t.bgB, 195);
        }
        drawBorder(rx, ry, rw, rh, t.brdR, t.brdG, t.brdB);

        if (g_langAr) drawArBitmap(AR_DETAILS_ROWS, AR_DETAILS_W, AR_DETAILS_H, rx + 30, ry + 18, 2, t.accR, t.accG, t.accB); else drawText("GAME DETAILS", rx + 30, ry + 24, 3, t.accR, t.accG, t.accB);
        int ix = rx + 30, iy = ry + 72, iw = 230, ih = 230;
        drawRect(ix, iy, iw, ih, t.bgR, t.bgG, t.bgB); drawBorder(ix, iy, iw, ih, t.brdR, t.brdG, t.brdB);
        SDL_Texture* tex = getIconTextureForGame(selGe);
        if (tex) { SDL_Rect dst = {ix + 2, iy + 2, iw - 4, ih - 4}; SDL_RenderCopy(g_renderer, tex, nullptr, &dst); }
        else drawTextClipped(g_iconStatus, ix + 30, iy + 104, 3, 10, 160, 185, 215);

        if (g_langAr) drawArBitmap(AR_VER_ROWS, AR_VER_W, AR_VER_H, rx + 286, ry + 78, 2, 145, 175, 210); else drawText("VERSION", rx + 286, ry + 84, 2, 145, 175, 210);
        drawText(selGe->version, rx + 286, ry + 112, 4, 80, 245, 175);
        char szBuf[48]; formatSize(computeGameSize(selGe), szBuf, sizeof(szBuf));
        if (g_langAr) drawArBitmap(AR_SIZE_ROWS, AR_SIZE_W, AR_SIZE_H, rx + 286, ry + 168, 2, 145, 175, 210); else drawText("GAME SIZE", rx + 286, ry + 174, 2, 145, 175, 210);
        drawText(szBuf, rx + 286, ry + 202, 3, 120, 245, 185);
        if (g_langAr) drawArBitmap(AR_FAV_ROWS, AR_FAV_W, AR_FAV_H, rx + 286, ry + 246, 2, 145, 175, 210); else drawText("FAVORITE", rx + 286, ry + 252, 2, 145, 175, 210);
        drawText(selGe->isFavorite ? "YES" : "NO", rx + 286, ry + 280, 3, selGe->isFavorite ? 255 : 185, selGe->isFavorite ? 215 : 200, selGe->isFavorite ? 75 : 220);

        if (g_langAr) drawArBitmap(AR_TITLE_ROWS, AR_TITLE_W, AR_TITLE_H, rx + 30, ry + 326, 2, 145, 175, 210); else drawText("TITLE", rx + 30, ry + 332, 2, 145, 175, 210);
        drawTextClipped(selGe->title, rx + 30, ry + 360, 3, 28, 245, 248, 255);
        if (g_langAr) drawArBitmap(AR_TID_ROWS, AR_TID_W, AR_TID_H, rx + 30, ry + 410, 2, 145, 175, 210); else drawText("TITLE ID", rx + 30, ry + 416, 2, 145, 175, 210);
        drawText(selGe->titleId, rx + 30, ry + 444, 4, t.accR, t.accG, t.accB);
        if (g_langAr) drawArBitmap(AR_STOR_ROWS, AR_STOR_W, AR_STOR_H, rx + 30, ry + 500, 2, 145, 175, 210); else drawText("STORAGE", rx + 30, ry + 506, 2, 145, 175, 210);
        drawText(selGe->isExternal ? "EXTERNAL (EXT0)" : "INTERNAL HDD", rx + 30, ry + 534, 2, 210, 225, 245);
        if (g_langAr) drawArBitmap(AR_SAVEPATH_ROWS, AR_SAVEPATH_W, AR_SAVEPATH_H, rx + 30, ry + 570, 2, 145, 175, 210); else drawText("SAVE PATH", rx + 30, ry + 576, 2, 145, 175, 210);
        char saveHint[96]; snprintf(saveHint, sizeof(saveHint), "/DATA/NEXORA_SAVES/%s", selGe->titleId);
        drawTextClipped(saveHint, rx + 30, ry + 604, 2, 38, 210, 225, 245);

        drawRect(rx + 24, ry + 654, rw - 48, 134, t.cardR, t.cardG, t.cardB, 235);
        drawBorder(rx + 24, ry + 654, rw - 48, 134, t.accR, t.accG, t.accB);
        drawText("X: LAUNCH      TRI: BACKUP SAVE", rx + 40, ry + 670, 2, 240, 248, 255);
        drawText("R2: RESTORE    L2: RESET ICON/PIC", rx + 40, ry + 698, 2, 130, 245, 195);
        drawText("LEFT: ICON0    TOUCHPAD: PIC1 BG", rx + 40, ry + 726, 2, 255, 220, 120);
        drawText("SQ: FAV  RIGHT: SORT  L3: FILTER", rx + 40, ry + 754, 2, 190, 220, 245);
    }

    if (g_langAr) { renderFooter(""); drawArBitmap(AR_FT_LIST_ROWS, AR_FT_LIST_W, AR_FT_LIST_H, (SCREEN_W - AR_FT_LIST_W * 2) / 2, SCREEN_H - 52, 2, 220, 235, 250); } else renderFooter("X LAUNCH  TRI SAVE  R2 RESTORE  LEFT ICON  TOUCH PIC1  L2 RESET  RIGHT SORT  O BACK");
}

static void renderFilePicker() {
    const Theme& t = T();
    renderHeader(g_pickerTarget == PICK_ICON ? "SELECT IMAGE FOR GAME ICON (512X512)" : "SELECT IMAGE FOR GAME BG (PIC1)");
    char info[160];
    if (g_pickerGameIdx >= 0 && g_pickerGameIdx < g_gameCount) {
        snprintf(info, sizeof(info), "TARGET: %s (%s)  DIR: %s", g_games[g_pickerGameIdx].title, g_games[g_pickerGameIdx].titleId, g_pickerDir);
    } else snprintf(info, sizeof(info), "DIR: %s", g_pickerDir);
    drawTextClipped(info, 60, 142, 2, 95, t.accR, t.accG, t.accB);

    int bx = 60, by = 180, bw = SCREEN_W - 120, bh = 790;
    drawRect(bx, by, bw, bh, t.hdrR, t.hdrG, t.hdrB); drawBorder(bx, by, bw, bh, t.brdR, t.brdG, t.brdB);
    int visible = 10;
    if (g_pickerIndex < g_pickerScroll) g_pickerScroll = g_pickerIndex;
    if (g_pickerIndex >= g_pickerScroll + visible) g_pickerScroll = g_pickerIndex - visible + 1;
    if (g_pickerCount == 0) { if (g_langAr) drawArBitmap(AR_NO_FILES_ROWS, AR_NO_FILES_W, AR_NO_FILES_H, bx + 40, by + 56, 2, 255, 175, 110); else drawText("NO FOLDERS OR IMAGES FOUND HERE", bx + 40, by + 60, 3, 255, 175, 110); }
    else {
        int rowH = 74;
        for (int i = 0; i < visible; i++) {
            int pos = g_pickerScroll + i; if (pos >= g_pickerCount) break;
            const FileItem* item = &g_pickerItems[pos]; bool sel = (pos == g_pickerIndex);
            int ryRow = by + 20 + i * rowH;
            drawRect(bx + 20, ryRow, bw - 40, rowH - 8, sel ? t.selR : t.cardR, sel ? t.selG : t.cardG, sel ? t.selB : t.cardB);
            if (sel) drawRect(bx + 20, ryRow, 8, rowH - 8, t.accR, t.accG, t.accB);
            char line[160]; snprintf(line, sizeof(line), "%s %s", item->isDir ? "[DIR]" : "[IMG]", item->name);
            drawTextClipped(line, bx + 44, ryRow + 20, 3, 72, item->isDir ? 255 : 140, item->isDir ? 225 : 245, item->isDir ? 120 : 195);
        }
    }
    if (g_langAr) { renderFooter(""); drawArBitmap(AR_FT_PICK_ROWS, AR_FT_PICK_W, AR_FT_PICK_H, (SCREEN_W - AR_FT_PICK_W * 2) / 2, SCREEN_H - 52, 2, 220, 235, 250); } else renderFooter("X OPEN/APPLY IMAGE   SQUARE SWITCH USB0/DATA   O CANCEL");
}

static void renderPkgInstaller() {
    const Theme& t = T();
    renderHeader(g_langAr ? "" : "PKG INSTALLER (USB0 / DATA)");
    if (g_langAr) drawArBitmap(AR_HDR_PKG_ROWS, AR_HDR_PKG_W, AR_HDR_PKG_H, 60, 84, 2, t.accR, t.accG, t.accB);
    char info[160]; snprintf(info, sizeof(info), "DIR: %s", g_pkgDir);
    drawTextClipped(info, 60, 142, 2, 95, t.accR, t.accG, t.accB);

    int bx = 60, by = 180, bw = SCREEN_W - 120, bh = 790;
    drawRect(bx, by, bw, bh, t.hdrR, t.hdrG, t.hdrB); drawBorder(bx, by, bw, bh, t.brdR, t.brdG, t.brdB);
    int visible = 10;
    if (g_pkgIndex < g_pkgScroll) g_pkgScroll = g_pkgIndex;
    if (g_pkgIndex >= g_pkgScroll + visible) g_pkgScroll = g_pkgIndex - visible + 1;
    if (g_pkgCount == 0) { if (g_langAr) drawArBitmap(AR_NO_FILES_ROWS, AR_NO_FILES_W, AR_NO_FILES_H, bx + 40, by + 56, 2, 255, 175, 110); else drawText("NO FOLDERS OR .PKG FILES FOUND HERE", bx + 40, by + 60, 3, 255, 175, 110); }
    else {
        int rowH = 74;
        for (int i = 0; i < visible; i++) {
            int pos = g_pkgScroll + i; if (pos >= g_pkgCount) break;
            const FileItem* item = &g_pkgItems[pos]; bool sel = (pos == g_pkgIndex);
            int ryRow = by + 20 + i * rowH;
            drawRect(bx + 20, ryRow, bw - 40, rowH - 8, sel ? t.selR : t.cardR, sel ? t.selG : t.cardG, sel ? t.selB : t.cardB);
            if (sel) drawRect(bx + 20, ryRow, 8, rowH - 8, t.accR, t.accG, t.accB);
            char line[160]; snprintf(line, sizeof(line), "%s %s", item->isDir ? "[DIR]" : "[PKG]", item->name);
            drawTextClipped(line, bx + 44, ryRow + 20, 3, 54, item->isDir ? 255 : 130, item->isDir ? 225 : 245, item->isDir ? 120 : 190);
            if (!item->isDir) {
                char sz[32]; formatSize(item->sizeBytes, sz, sizeof(sz));
                drawText(sz, bx + bw - 260, ryRow + 22, 3, 240, 245, 255);
            }
        }
    }
    if (g_langAr) { renderFooter(""); drawArBitmap(AR_FT_PKG_ROWS, AR_FT_PKG_W, AR_FT_PKG_H, (SCREEN_W - AR_FT_PKG_W * 2) / 2, SCREEN_H - 52, 2, 220, 235, 250); } else renderFooter("X OPEN/INSTALL PKG   TRI SAVE MANAGER   SQ SWITCH USB0/DATA   O BACK");
}

static void renderSaveManager() {
    const Theme& t = T();
    renderHeader(g_saveMgrUsb ? "SAVE BACKUPS MANAGER (USB0)" : "SAVE BACKUPS MANAGER (/DATA)");
    int bx = 60, by = 165, bw = SCREEN_W - 120, bh = 800;
    drawRect(bx, by, bw, bh, t.hdrR, t.hdrG, t.hdrB); drawBorder(bx, by, bw, bh, t.brdR, t.brdG, t.brdB);
    int visible = 10;
    if (g_saveIndex < g_saveScroll) g_saveScroll = g_saveIndex;
    if (g_saveIndex >= g_saveScroll + visible) g_saveScroll = g_saveIndex - visible + 1;
    if (g_saveCount == 0) { if (g_langAr) drawArBitmap(AR_NO_SAVES_ROWS, AR_NO_SAVES_W, AR_NO_SAVES_H, bx + 40, by + 66, 2, 255, 175, 110); else drawText("NO SAVE BACKUPS FOUND IN THIS LOCATION", bx + 40, by + 70, 3, 255, 175, 110); }
    else {
        int rowH = 74;
        for (int i = 0; i < visible; i++) {
            int pos = g_saveScroll + i; if (pos >= g_saveCount) break;
            const SaveBackupItem* it = &g_saveItems[pos]; bool sel = (pos == g_saveIndex);
            int ryRow = by + 20 + i * rowH;
            drawRect(bx + 20, ryRow, bw - 40, rowH - 8, sel ? t.selR : t.cardR, sel ? t.selG : t.cardG, sel ? t.selB : t.cardB);
            if (sel) drawRect(bx + 20, ryRow, 8, rowH - 8, t.accR, t.accG, t.accB);
            int gIdx = findGameIndex(it->titleId);
            char nameBuf[140];
            snprintf(nameBuf, sizeof(nameBuf), "%s  (%s)", it->titleId, (gIdx >= 0) ? g_games[gIdx].title : "BACKUP");
            drawTextClipped(nameBuf, bx + 44, ryRow + 20, 3, 46, 245, 248, 255);
            char sz[32], info[64]; formatSize(it->totalBytes, sz, sizeof(sz));
            snprintf(info, sizeof(info), "%d FILES  %s", it->fileCount, sz);
            drawText(info, bx + bw - 380, ryRow + 22, 3, 120, 245, 185);
        }
    }
    if (g_langAr) { renderFooter(""); drawArBitmap(AR_FT_SAVE_ROWS, AR_FT_SAVE_W, AR_FT_SAVE_H, (SCREEN_W - AR_FT_SAVE_W * 2) / 2, SCREEN_H - 52, 2, 220, 235, 250); } else renderFooter("X RESTORE SAVE   TRI DELETE BACKUP   SQ SWITCH /DATA & USB0   L1 PKG INSTALLER   O BACK");
}

static void renderSystemInfo() {
    refreshSystemStats(false);
    const Theme& t = T();
    renderHeader(g_langAr ? "" : "SYSTEM, STORAGE & DIAGNOSTICS");
    if (g_langAr) drawArBitmap(AR_HDR_SYS_ROWS, AR_HDR_SYS_W, AR_HDR_SYS_H, 60, 84, 2, t.accR, t.accG, t.accB);
    drawRect(60, 160, 880, 775, t.hdrR, t.hdrG, t.hdrB); drawBorder(60, 160, 880, 775, t.brdR, t.brdG, t.brdB);
    if (g_langAr) drawArBitmap(AR_SYS_CON_ROWS, AR_SYS_CON_W, AR_SYS_CON_H, 100, 192, 2, t.accR, t.accG, t.accB); else drawText("CONSOLE & STORAGE", 100, 198, 4, t.accR, t.accG, t.accB);
    char b[160];
    snprintf(b, sizeof(b), "UNJAIL: %d (%s)  FW: %s", g_unjailStatus, g_unjailStatus == 0 ? "OK" : "FAIL", g_fwVersion);
    drawText(b, 100, 274, 3, g_unjailStatus == 0 ? 70 : 255, g_unjailStatus == 0 ? 240 : 110, g_unjailStatus == 0 ? 165 : 110);
    if (g_cpuTempC > 0) snprintf(b, sizeof(b), "CPU TEMP: %d C", g_cpuTempC); else snprintf(b, sizeof(b), "CPU TEMP: N/A");
    drawText(b, 100, 338, 3, 255, 200, 100);
    if (g_socTempC > 0) snprintf(b, sizeof(b), "SOC TEMP: %d C", g_socTempC); else snprintf(b, sizeof(b), "SOC TEMP: N/A");
    drawText(b, 100, 400, 3, 255, 200, 100);
    if (g_hddValid) {
        uint64_t used = (g_hddTotalGB > g_hddFreeGB) ? (g_hddTotalGB - g_hddFreeGB) : 0;
        snprintf(b, sizeof(b), "INTERNAL HDD: %llu GB FREE / %llu GB (USED %llu GB)", (unsigned long long)g_hddFreeGB, (unsigned long long)g_hddTotalGB, (unsigned long long)used);
    } else snprintf(b, sizeof(b), "INTERNAL HDD: N/A");
    drawTextClipped(b, 100, 468, 2, 52, 120, 245, 185);
    if (g_usbValid) snprintf(b, sizeof(b), "USB0: %llu GB FREE / %llu GB", (unsigned long long)g_usbFreeGB, (unsigned long long)g_usbTotalGB);
    else snprintf(b, sizeof(b), "USB0: NOT MOUNTED");
    drawText(b, 100, 522, 2, g_usbValid ? 120 : 255, g_usbValid ? 245 : 165, g_usbValid ? 185 : 110);
    snprintf(b, sizeof(b), "GAMES: %d  SFO: %d  ICONS: %d", g_gameCount, g_sfoOkCount, g_iconsFoundCount);
    drawText(b, 100, 592, 3, 240, 245, 255);
    snprintf(b, sizeof(b), "DIRS SCANNED: %d", g_dirsScanned); drawText(b, 100, 652, 3, 210, 225, 245);
    snprintf(b, sizeof(b), "THEME: %s  (SQUARE TO SWITCH)", t.name); drawText(b, 100, 712, 2, t.accR, t.accG, t.accB);
    drawRect(100, 782, 790, 96, t.cardR, t.cardG, t.cardB); drawBorder(100, 782, 790, 96, t.accR, t.accG, t.accB);
    if (g_langAr) drawArBitmap(AR_SYS_BK1_ROWS, AR_SYS_BK1_W, AR_SYS_BK1_H, 130, 800, 2, 255, 255, 255); else drawText("PRESS TRIANGLE (OR R3) TO BACKUP", 130, 804, 3, 255, 255, 255);
    if (g_langAr) drawArBitmap(AR_SYS_BK2_ROWS, AR_SYS_BK2_W, AR_SYS_BK2_H, 130, 840, 2, 120, 245, 185); else drawText("ALL GAME SAVES -> /DATA & USB0", 130, 842, 2, 120, 245, 185);

    drawRect(980, 160, 880, 775, t.hdrR, t.hdrG, t.hdrB); drawBorder(980, 160, 880, 775, t.brdR, t.brdG, t.brdB);
    if (g_langAr) drawArBitmap(AR_SYS_PAD_ROWS, AR_SYS_PAD_W, AR_SYS_PAD_H, 1020, 192, 2, t.accR, t.accG, t.accB); else drawText("DUALSHOCK 4 & CONTROLS", 1020, 198, 4, t.accR, t.accG, t.accB);
    snprintf(b, sizeof(b), "PAD HANDLE: %d   USER: %d", g_padHandle, g_userId); drawText(b, 1020, 274, 3, 240, 245, 255);
    snprintf(b, sizeof(b), "CONNECTED: %s", g_padState.connected ? "YES" : "NO");
    drawText(b, 1020, 338, 3, g_padState.connected ? 70 : 255, g_padState.connected ? 240 : 110, g_padState.connected ? 165 : 110);
    snprintf(b, sizeof(b), "BUTTONS: 0X%08X", g_padState.buttons); drawText(b, 1020, 402, 3, t.accR, t.accG, t.accB);
    snprintf(b, sizeof(b), "L-STICK: X=%d Y=%d", g_padState.leftStick.x, g_padState.leftStick.y); drawText(b, 1020, 466, 3, 210, 225, 245);
    snprintf(b, sizeof(b), "R-STICK: X=%d Y=%d", g_padState.rightStick.x, g_padState.rightStick.y); drawText(b, 1020, 530, 3, 210, 225, 245);
    snprintf(b, sizeof(b), "TRIGGERS: L2=%d R2=%d", g_padState.analogButtons.l2, g_padState.analogButtons.r2); drawText(b, 1020, 594, 3, 210, 225, 245);

    drawRect(1020, 668, 800, 102, t.cardR, t.cardG, t.cardB); drawBorder(1020, 668, 800, 102, t.accR, t.accG, t.accB);
    snprintf(b, sizeof(b), "FAN TARGET: %d C  (%s)", g_fanTargetC, g_fanLastRet == 0 ? "APPLIED" : (g_fanLastRet == -999 ? "DEFAULT" : "ERR"));
    drawText(b, 1045, 690, 3, 255, 210, 110);
    if (g_langAr) drawArBitmap(AR_SYS_FANH_ROWS, AR_SYS_FANH_W, AR_SYS_FANH_H, 1045, 728, 2, 185, 215, 245); else drawText("LEFT/RIGHT: 60C / 65C / 70C / 75C / 79C", 1045, 730, 2, 185, 215, 245);

    drawRect(1020, 782, 800, 96, t.cardR, t.cardG, t.cardB); drawBorder(1020, 782, 800, 96, g_webRunning ? 80 : 255, g_webRunning ? 245 : 140, g_webRunning ? 170 : 120);
    if (g_webRunning) snprintf(b, sizeof(b), "WEB: http://%s:%d", g_ps4IpStr, WEB_PORT);
    else snprintf(b, sizeof(b), "WEB PANEL: STOPPED");
    drawText(b, 1045, 804, 3, g_webRunning ? 80 : 255, g_webRunning ? 245 : 140, g_webRunning ? 170 : 120);
    if (g_langAr) drawArBitmap(AR_SYS_WEBH_ROWS, AR_SYS_WEBH_W, AR_SYS_WEBH_H, 1045, 840, 2, 185, 215, 245); else drawText("PRESS L2 TO START / STOP ANDROID WEB PANEL", 1045, 842, 2, 185, 215, 245);

    if (g_langAr) { renderFooter(""); drawArBitmap(AR_FT_SYS_ROWS, AR_FT_SYS_W, AR_FT_SYS_H, (SCREEN_W - AR_FT_SYS_W * 2) / 2, SCREEN_H - 52, 2, 220, 235, 250); } else renderFooter("L/R FAN  L2 WEB  R2 AR/EN  TRI BACKUP  SQ THEME  O BACK");
}

// ---------------------------------------------------------------------------
// Input handling
// ---------------------------------------------------------------------------
static uint32_t g_holdDirMask = 0;
static uint32_t g_holdStartMs = 0;
static uint32_t g_lastRepeatMs = 0;

static void handleInput() {
    if (g_padHandle < 0) return;
    if (scePadReadState(g_padHandle, &g_padState) != 0) return;
    uint32_t curr = g_padState.buttons;

    // Map Left Analog Stick gently onto D-pad directions for smooth navigation
    uint32_t stickDir = 0;
    if (g_padState.leftStick.y < 60) stickDir |= ORBIS_PAD_BUTTON_UP;
    else if (g_padState.leftStick.y > 195) stickDir |= ORBIS_PAD_BUTTON_DOWN;
    if (g_padState.leftStick.x < 60) stickDir |= ORBIS_PAD_BUTTON_LEFT;
    else if (g_padState.leftStick.x > 195) stickDir |= ORBIS_PAD_BUTTON_RIGHT;
    curr |= stickDir;

    uint32_t pressed = curr & (~g_prevButtons);
    g_prevButtons = curr;

    // Smooth auto-repeat when holding UP/DOWN/LEFT/RIGHT (0ms initial, 300ms delay, 70ms repeat)
    const uint32_t DIR_MASK = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    uint32_t heldDirs = curr & DIR_MASK;
    uint32_t nowMs = SDL_GetTicks();
    if (heldDirs != 0) {
        if (heldDirs != g_holdDirMask) {
            g_holdDirMask = heldDirs;
            g_holdStartMs = nowMs;
            g_lastRepeatMs = nowMs;
        } else if (nowMs - g_holdStartMs >= 300 && nowMs - g_lastRepeatMs >= 70) {
            pressed |= heldDirs;
            g_lastRepeatMs = nowMs;
        }
    } else {
        g_holdDirMask = 0;
    }

    if (pressed & ORBIS_PAD_BUTTON_OPTIONS) { g_running.store(false); return; }

    if (g_screen == SCREEN_FILE_PICKER) {
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) { g_screen = g_pickerReturnScreen; return; }
        if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            if (strncmp(g_pickerDir, "/mnt/usb0", 9) == 0) loadDirFiltered("/data", false, g_pickerDir, g_pickerItems, &g_pickerCount, &g_pickerIndex, &g_pickerScroll);
            else if (dirExists("/mnt/usb0")) loadDirFiltered("/mnt/usb0", false, g_pickerDir, g_pickerItems, &g_pickerCount, &g_pickerIndex, &g_pickerScroll);
            else setToast("USB0 NOT MOUNTED", true, 2500);
            return;
        }
        if (g_pickerCount == 0) return;
        if (pressed & ORBIS_PAD_BUTTON_UP) g_pickerIndex = (g_pickerIndex > 0) ? g_pickerIndex - 1 : g_pickerCount - 1;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN) g_pickerIndex = (g_pickerIndex + 1 < g_pickerCount) ? g_pickerIndex + 1 : 0;
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            const FileItem* item = &g_pickerItems[g_pickerIndex];
            if (item->isDir) {
                if (strcmp(item->name, "..") == 0) {
                    char parent[512]; snprintf(parent, sizeof(parent), "%s", g_pickerDir);
                    char* slash = strrchr(parent, '/');
                    if (slash && slash != parent) *slash = '\0'; else strcpy(parent, "/");
                    loadDirFiltered(parent, false, g_pickerDir, g_pickerItems, &g_pickerCount, &g_pickerIndex, &g_pickerScroll);
                } else {
                    char nextDir[640];
                    if (strcmp(g_pickerDir, "/") == 0) snprintf(nextDir, sizeof(nextDir), "/%s", item->name);
                    else snprintf(nextDir, sizeof(nextDir), "%s/%s", g_pickerDir, item->name);
                    loadDirFiltered(nextDir, false, g_pickerDir, g_pickerItems, &g_pickerCount, &g_pickerIndex, &g_pickerScroll);
                }
            } else if (g_pickerGameIdx >= 0 && g_pickerGameIdx < g_gameCount) {
                char imgPath[640];
                if (strcmp(g_pickerDir, "/") == 0) snprintf(imgPath, sizeof(imgPath), "/%s", item->name);
                else snprintf(imgPath, sizeof(imgPath), "%s/%s", g_pickerDir, item->name);
                applyCustomImageToSystem(&g_games[g_pickerGameIdx], imgPath, g_pickerTarget);
                g_screen = g_pickerReturnScreen;
            }
        }
        return;
    }

    if (g_screen == SCREEN_PKG_INSTALLER) {
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) { g_screen = SCREEN_HOME; return; }
        if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) { g_saveMgrUsb = dirExists("/mnt/usb0"); loadSaveBackupsList(); g_screen = SCREEN_SAVE_MANAGER; return; }
        if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            if (strncmp(g_pkgDir, "/mnt/usb0", 9) == 0) loadDirFiltered("/data", true, g_pkgDir, g_pkgItems, &g_pkgCount, &g_pkgIndex, &g_pkgScroll);
            else if (dirExists("/mnt/usb0")) loadDirFiltered("/mnt/usb0", true, g_pkgDir, g_pkgItems, &g_pkgCount, &g_pkgIndex, &g_pkgScroll);
            else setToast("USB0 NOT MOUNTED", true, 2500);
            return;
        }
        if (g_pkgCount == 0) return;
        if (pressed & ORBIS_PAD_BUTTON_UP) g_pkgIndex = (g_pkgIndex > 0) ? g_pkgIndex - 1 : g_pkgCount - 1;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN) g_pkgIndex = (g_pkgIndex + 1 < g_pkgCount) ? g_pkgIndex + 1 : 0;
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            const FileItem* item = &g_pkgItems[g_pkgIndex];
            if (item->isDir) {
                if (strcmp(item->name, "..") == 0) {
                    char parent[512]; snprintf(parent, sizeof(parent), "%s", g_pkgDir);
                    char* slash = strrchr(parent, '/');
                    if (slash && slash != parent) *slash = '\0'; else strcpy(parent, "/");
                    loadDirFiltered(parent, true, g_pkgDir, g_pkgItems, &g_pkgCount, &g_pkgIndex, &g_pkgScroll);
                } else {
                    char nextDir[640];
                    if (strcmp(g_pkgDir, "/") == 0) snprintf(nextDir, sizeof(nextDir), "/%s", item->name);
                    else snprintf(nextDir, sizeof(nextDir), "%s/%s", g_pkgDir, item->name);
                    loadDirFiltered(nextDir, true, g_pkgDir, g_pkgItems, &g_pkgCount, &g_pkgIndex, &g_pkgScroll);
                }
            } else {
                char pkgPath[640];
                if (strcmp(g_pkgDir, "/") == 0) snprintf(pkgPath, sizeof(pkgPath), "/%s", item->name);
                else snprintf(pkgPath, sizeof(pkgPath), "%s/%s", g_pkgDir, item->name);
                installPkgFile(pkgPath);
            }
        }
        return;
    }

    if (g_screen == SCREEN_SAVE_MANAGER) {
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) { g_screen = SCREEN_HOME; return; }
        if (pressed & ORBIS_PAD_BUTTON_L1) {
            loadDirFiltered(dirExists("/mnt/usb0") ? "/mnt/usb0" : "/data", true, g_pkgDir, g_pkgItems, &g_pkgCount, &g_pkgIndex, &g_pkgScroll);
            g_screen = SCREEN_PKG_INSTALLER; return;
        }
        if (pressed & ORBIS_PAD_BUTTON_SQUARE) { g_saveMgrUsb = !g_saveMgrUsb; loadSaveBackupsList(); return; }
        if (g_saveCount == 0) return;
        if (pressed & ORBIS_PAD_BUTTON_UP) g_saveIndex = (g_saveIndex > 0) ? g_saveIndex - 1 : g_saveCount - 1;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN) g_saveIndex = (g_saveIndex + 1 < g_saveCount) ? g_saveIndex + 1 : 0;
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            char srcRoot[256];
            snprintf(srcRoot, sizeof(srcRoot), "%s/%s", g_saveMgrUsb ? SAVE_BACKUP_USB : SAVE_BACKUP_INTERNAL, g_saveItems[g_saveIndex].titleId);
            restoreSavesFromRoot(g_saveItems[g_saveIndex].titleId, srcRoot, g_saveMgrUsb ? "USB0" : "/DATA");
        } else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
            char delRoot[256], tid[16];
            snprintf(tid, sizeof(tid), "%s", g_saveItems[g_saveIndex].titleId);
            snprintf(delRoot, sizeof(delRoot), "%s/%s", g_saveMgrUsb ? SAVE_BACKUP_USB : SAVE_BACKUP_INTERNAL, tid);
            deleteDirRecursive(delRoot, 0);
            loadSaveBackupsList();
            char msg[128]; snprintf(msg, sizeof(msg), "DELETED BACKUP: %s", tid);
            setToast(msg, false, 3500);
        }
        return;
    }

    if (pressed & ORBIS_PAD_BUTTON_R3) { exportAllGamesSaves(); return; }
    if (pressed & (ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_L1)) {
        scanAllGames(); refreshSystemStats(true);
        setToast("LIBRARY & STATS REFRESHED", false, 2500); return;
    }

    if (g_screen == SCREEN_HOME) {
        if (pressed & ORBIS_PAD_BUTTON_LEFT) g_homeIndex = (g_homeIndex + 3) % 4;
        else if (pressed & ORBIS_PAD_BUTTON_RIGHT) g_homeIndex = (g_homeIndex + 1) % 4;
        else if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            g_themeIdx = (g_themeIdx + 1) % 4; saveConfig();
            char msg[64]; snprintf(msg, sizeof(msg), "THEME: %s", T().name);
            setToast(msg, false, 2000);
        } else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
            if (g_lastPlayedId[0] != '\0') launchGameByTitleId(g_lastPlayedId);
            else setToast("NO LAST PLAYED GAME YET", true, 2500);
        } else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            g_listIndex = 0; g_scrollOffset = 0;
            if (g_homeIndex == 0) g_screen = SCREEN_LIBRARY;
            else if (g_homeIndex == 1) g_screen = SCREEN_FAVORITES;
            else if (g_homeIndex == 2) {
                loadDirFiltered(dirExists("/mnt/usb0") ? "/mnt/usb0" : "/data", true, g_pkgDir, g_pkgItems, &g_pkgCount, &g_pkgIndex, &g_pkgScroll);
                g_screen = SCREEN_PKG_INSTALLER;
            } else g_screen = SCREEN_SYSTEM;
        }
    } else if (g_screen == SCREEN_LIBRARY || g_screen == SCREEN_FAVORITES) {
        bool onlyFavs = (g_screen == SCREEN_FAVORITES);
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) { g_screen = SCREEN_HOME; return; }
        if (pressed & ORBIS_PAD_BUTTON_RIGHT) {
            g_sortMode = (SortMode)((g_sortMode + 1) % 4);
            char msg[64]; snprintf(msg, sizeof(msg), "SORT: %s", sortModeName()); setToast(msg, false, 2000); return;
        }
        if (pressed & ORBIS_PAD_BUTTON_L3) {
            g_filterMode = (FilterMode)((g_filterMode + 1) % 3); g_listIndex = 0; g_scrollOffset = 0;
            char msg[64]; snprintf(msg, sizeof(msg), "FILTER: %s", filterModeName()); setToast(msg, false, 2000); return;
        }
        int indices[MAX_GAMES];
        int total = buildFilteredIndices(indices, MAX_GAMES, onlyFavs);
        if (total == 0) return;

        if (pressed & ORBIS_PAD_BUTTON_UP) g_listIndex = (g_listIndex > 0) ? g_listIndex - 1 : total - 1;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN) g_listIndex = (g_listIndex + 1 < total) ? g_listIndex + 1 : 0;
        else if (pressed & ORBIS_PAD_BUTTON_LEFT) openFilePickerForGame(indices[g_listIndex], PICK_ICON, g_screen);
        else if (pressed & ORBIS_PAD_BUTTON_TOUCH_PAD) openFilePickerForGame(indices[g_listIndex], PICK_PIC, g_screen);
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) launchGameByTitleId(g_games[indices[g_listIndex]].titleId);
        else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) exportSelectedGameSaves(&g_games[indices[g_listIndex]]);
        else if (pressed & ORBIS_PAD_BUTTON_R2) restoreSelectedGameSaves(g_games[indices[g_listIndex]].titleId);
        else if (pressed & ORBIS_PAD_BUTTON_L2) restoreOriginalIconAndPic(&g_games[indices[g_listIndex]]);
        else if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            const GameEntry* ge = &g_games[indices[g_listIndex]];
            bool added = toggleFavoriteId(ge->titleId);
            char msg[128]; snprintf(msg, sizeof(msg), "%s %s", added ? "ADDED TO FAVORITES:" : "REMOVED FROM FAVORITES:", ge->titleId);
            setToast(msg, false, 2800);
        }
    } else if (g_screen == SCREEN_SYSTEM) {
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) g_screen = SCREEN_HOME;
        else if (pressed & ORBIS_PAD_BUTTON_LEFT) cycleFanPreset(-1);
        else if (pressed & ORBIS_PAD_BUTTON_RIGHT) cycleFanPreset(1);
        else if (pressed & ORBIS_PAD_BUTTON_L2) {
            if (g_webRunning) { stopWebServer(); setToast("WEB PANEL STOPPED", false, 2500); }
            else if (startWebServer()) {
                char msg[128]; snprintf(msg, sizeof(msg), "WEB PANEL: http://%s:%d", g_ps4IpStr, WEB_PORT);
                setToast(msg, false, 4500);
            } else setToast("WEB PANEL START FAILED", true, 4000);
        }
        else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) exportAllGamesSaves();
        else if (pressed & ORBIS_PAD_BUTTON_R2) {
            g_langAr = !g_langAr;
            g_langUserOverride = g_langAr ? 1 : 0;
            saveConfig();
            setToast(g_langAr ? "LANGUAGE: ARABIC (PIXEL)" : "LANGUAGE: ENGLISH", false, 2500);
        }
        else if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            g_themeIdx = (g_themeIdx + 1) % 4; saveConfig();
            char msg[64]; snprintf(msg, sizeof(msg), "THEME: %s", T().name); setToast(msg, false, 2000);
        }
    }
}

int main(int argc, char* argv[]) {
    (void)argc; (void)argv;
    g_unjailStatus = doUnjail();

    sceUserServiceInitialize(nullptr);
    sceUserServiceGetInitialUser(&g_userId);
    scePadInit();
    g_padHandle = scePadOpen(g_userId, 0, 0, nullptr);
    memset(&g_padState, 0, sizeof(g_padState));

    if (SDL_Init(SDL_INIT_VIDEO) != 0) cleanExitToHome();
    g_window = SDL_CreateWindow("NEXORA GAME STUDIO v01.04", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
    if (!g_window) cleanExitToHome();
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, 0);
    if (!g_renderer) cleanExitToHome();

    mkdirRecursive(NEXORA_ROOT_DIR);
    mkdirRecursive(CUSTOM_ICONS_DIR);
    mkdirRecursive(CUSTOM_PICS_DIR);
    mkdirRecursive(ICON_BACKUP_DIR);
    mkdirRecursive(SAVE_BACKUP_INTERNAL);
    mkdirRecursive(WEB_UPLOAD_DIR);
    mkdirRecursive(NEXORA_PKGS_DIR);
    loadConfig();
    detectPs4SystemLanguage();
    // Web Panel starts on demand (L2 in SYSTEM INFO) so startup stays 100% safe
    scanAllGames();
    refreshSystemStats(true);

    while (g_running.load()) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) if (ev.type == SDL_QUIT) g_running.store(false);
        handleInput();
        if (g_screen == SCREEN_HOME) renderHome();
        else if (g_screen == SCREEN_LIBRARY) renderListScreen(false);
        else if (g_screen == SCREEN_FAVORITES) renderListScreen(true);
        else if (g_screen == SCREEN_FILE_PICKER) renderFilePicker();
        else if (g_screen == SCREEN_PKG_INSTALLER) renderPkgInstaller();
        else if (g_screen == SCREEN_SAVE_MANAGER) renderSaveManager();
        else renderSystemInfo();
        SDL_RenderPresent(g_renderer);
        SDL_Delay(16);
    }

    stopWebServer();
    cleanExitToHome();
    return 0;
}
