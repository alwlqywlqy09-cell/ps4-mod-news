#include <SDL2/SDL.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <errno.h>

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

static const int SCREEN_W = 1920;
static const int SCREEN_H = 1080;
static const int MAX_GAMES = 256;
static const int MAX_FAVS = 256;
static const int MAX_PICKER_ITEMS = 256;
static const int ICON_SIZE = 512;
static const size_t MAX_IMAGE_FILE_SIZE = 6 * 1024 * 1024;

static const char* FAV_FILE_PATH = "/data/nexora_favorites.txt";
static const char* CUSTOM_ICONS_DIR = "/data/nexora_icons";
static const char* ICON_BACKUP_DIR = "/data/nexora_icon_backups";
static const char* SAVE_BACKUP_INTERNAL = "/data/nexora_saves";
static const char* SAVE_BACKUP_USB = "/mnt/usb0/nexora_saves";

enum AppScreen {
    SCREEN_HOME = 0,
    SCREEN_LIBRARY = 1,
    SCREEN_FAVORITES = 2,
    SCREEN_SYSTEM = 3,
    SCREEN_FILE_PICKER = 4
};

enum SortMode {
    SORT_TITLE_ID = 0,
    SORT_NAME = 1,
    SORT_VERSION = 2,
    SORT_FAV_FIRST = 3
};

enum FilterMode {
    FILTER_ALL = 0,
    FILTER_INTERNAL = 1,
    FILTER_EXTERNAL = 2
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

// System info cache
static int g_cpuTempC = -1;
static int g_socTempC = -1;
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

// File picker state
static int g_pickerGameIdx = -1;
static AppScreen g_pickerReturnScreen = SCREEN_LIBRARY;
static char g_pickerDir[512] = "/data";
static FileItem g_pickerItems[MAX_PICKER_ITEMS];
static int g_pickerCount = 0;
static int g_pickerIndex = 0;
static int g_pickerScroll = 0;

// Image buffer & texture caches
static uint8_t g_imgFileBuf[MAX_IMAGE_FILE_SIZE];
static SDL_Texture* g_iconTex = nullptr;
static char g_iconTexTitleId[16] = "";
static char g_iconStatus[32] = "NO ICON";
static SDL_Texture* g_picTex = nullptr;
static char g_picTexTitleId[16] = "";

// Toast notification
static char g_toastText[220] = "";
static uint32_t g_toastExpireMs = 0;
static bool g_toastIsError = false;
static bool g_running = true;

// ---------------------------------------------------------------------------
// Minimal 5x7 bitmap font
// ---------------------------------------------------------------------------
struct Glyph { char c; uint8_t rows[7]; };
static const Glyph FONT_5X7[] = {
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
    {',', {0x00,0x00,0x00,0x00,0x04,0x04,0x08}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'_', {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
    {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'=', {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}},
    {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
    {'?', {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}},
    {'\'',{0x04,0x04,0x08,0x00,0x00,0x00,0x00}},
    {'&', {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}},
    {'*', {0x00,0x15,0x0E,0x1F,0x0E,0x15,0x00}},
    {'#', {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00}},
    {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
    {'%', {0x19,0x1A,0x02,0x04,0x08,0x0B,0x13}}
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

static void drawText(const char* text, int x, int y, int scale, uint8_t r, uint8_t g, uint8_t b) {
    if (!text) return;
    SDL_SetRenderDrawColor(g_renderer, r, g, b, 255);
    int cx = x;
    for (const char* p = text; *p; p++) {
        if (*p == '\n') { cx = x; y += 9 * scale; continue; }
        const uint8_t* rows = findGlyph(*p);
        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 5; col++) {
                if (rows[row] & (1 << (4 - col))) {
                    SDL_Rect px = {cx + col * scale, y + row * scale, scale, scale};
                    SDL_RenderFillRect(g_renderer, &px);
                }
            }
        }
        cx += 6 * scale;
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
    snprintf(g_toastText, sizeof(g_toastText), "%s", msg ? msg : "");
    g_toastIsError = isError;
    g_toastExpireMs = SDL_GetTicks() + durationMs;
}

// ---------------------------------------------------------------------------
// Utility & Jailbreak helpers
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

static bool isImageFileName(const char* name) {
    const char* dot = strrchr(name, '.');
    if (!dot) return false;
    return (icaseCmp(dot, ".png") == 0 || icaseCmp(dot, ".jpg") == 0 ||
            icaseCmp(dot, ".jpeg") == 0 || icaseCmp(dot, ".bmp") == 0);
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
    else if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        double gb = (double)bytes / (1024.0 * 1024.0 * 1024.0);
        snprintf(out, outSz, "%.2f GB", gb);
    } else {
        double mb = (double)bytes / (1024.0 * 1024.0);
        snprintf(out, outSz, "%.1f MB", mb);
    }
}

static uint64_t computeGameSize(GameEntry* ge) {
    if (ge->sizeComputed) return ge->sizeBytes;
    ge->sizeComputed = true;
    uint64_t total = 0;
    const char* pkgPaths[] = {
        "/user/app/%s/app.pkg",
        "/user/patch/%s/patch.pkg",
        "/mnt/ext0/user/app/%s/app.pkg",
        "/mnt/ext0/user/patch/%s/patch.pkg"
    };
    char path[256];
    struct stat st;
    for (size_t i = 0; i < sizeof(pkgPaths) / sizeof(pkgPaths[0]); i++) {
        snprintf(path, sizeof(path), pkgPaths[i], ge->titleId);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) total += (uint64_t)st.st_size;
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
    for (int i = 0; i < g_favCount; i++) {
        write(fd, g_favs[i], strlen(g_favs[i]));
        write(fd, "\n", 1);
    }
    close(fd);
}

static bool isFavoriteId(const char* titleId) {
    for (int i = 0; i < g_favCount; i++) {
        if (strcmp(g_favs[i], titleId) == 0) return true;
    }
    return false;
}

static bool toggleFavoriteId(const char* titleId) {
    for (int i = 0; i < g_favCount; i++) {
        if (strcmp(g_favs[i], titleId) == 0) {
            for (int j = i; j < g_favCount - 1; j++) strcpy(g_favs[j], g_favs[j + 1]);
            g_favCount--;
            saveFavorites();
            for (int k = 0; k < g_gameCount; k++) {
                if (strcmp(g_games[k].titleId, titleId) == 0) g_games[k].isFavorite = false;
            }
            return false;
        }
    }
    if (g_favCount < MAX_FAVS) {
        snprintf(g_favs[g_favCount], sizeof(g_favs[g_favCount]), "%s", titleId);
        g_favCount++;
        saveFavorites();
        for (int k = 0; k < g_gameCount; k++) {
            if (strcmp(g_games[k].titleId, titleId) == 0) g_games[k].isFavorite = true;
        }
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// PARAM.SFO Parser & System Info (Temp / Storage / Firmware)
// ---------------------------------------------------------------------------
static uint32_t readU32LE(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t readU16LE(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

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

    uint32_t keyTableStart = readU32LE(buf + 8);
    uint32_t dataTableStart = readU32LE(buf + 12);
    uint32_t entryCount = readU32LE(buf + 16);
    if (keyTableStart >= (uint32_t)total || dataTableStart >= (uint32_t)total) return false;

    bool gotAny = false;
    for (uint32_t i = 0; i < entryCount; i++) {
        uint32_t entryOff = 20 + i * 16;
        if (entryOff + 16 > (uint32_t)total) break;
        uint16_t keyOff = readU16LE(buf + entryOff);
        uint16_t dataFmt = readU16LE(buf + entryOff + 2);
        uint32_t dataLen = readU32LE(buf + entryOff + 4);
        uint32_t dataOff = readU32LE(buf + entryOff + 12);
        uint32_t kPos = keyTableStart + keyOff;
        uint32_t dPos = dataTableStart + dataOff;
        if (kPos >= (uint32_t)total || dPos >= (uint32_t)total) continue;
        if (dPos + dataLen > (uint32_t)total) dataLen = (uint32_t)total - dPos;

        const char* key = (const char*)(buf + kPos);
        if (dataFmt == 0x0404 && outSysVer && strcmp(key, "SYSTEM_VER") == 0 && dataLen >= 4) {
            *outSysVer = readU32LE(buf + dPos);
            gotAny = true;
        } else if (dataFmt == 0x0204 || dataFmt == 0x0004) {
            char val[256];
            size_t copyLen = dataLen < sizeof(val) - 1 ? dataLen : sizeof(val) - 1;
            memcpy(val, buf + dPos, copyLen);
            val[copyLen] = '\0';
            if (outTitle && strcmp(key, "TITLE") == 0) { sanitizeText(outTitle, titleSz, val); if (outTitle[0]) gotAny = true; }
            else if (outAppVer && strcmp(key, "APP_VER") == 0) { sanitizeText(outAppVer, verSz, val); if (outAppVer[0]) gotAny = true; }
            else if (outVer && strcmp(key, "VERSION") == 0) { sanitizeText(outVer, outVerSz, val); if (outVer[0]) gotAny = true; }
        }
    }
    return gotAny;
}

static void refreshSystemStats(bool force) {
    uint32_t now = SDL_GetTicks();
    if (!force && (now - g_lastSysRefreshMs) < 3000) return;
    g_lastSysRefreshMs = now;

    // Storage info via POSIX statvfs
    struct statvfs vfs;
    if (statvfs("/user", &vfs) == 0 && vfs.f_blocks > 0) {
        g_hddValid = true;
        g_hddTotalGB = ((uint64_t)vfs.f_blocks * vfs.f_frsize) / (1024ULL * 1024ULL * 1024ULL);
        g_hddFreeGB  = ((uint64_t)vfs.f_bavail * vfs.f_frsize) / (1024ULL * 1024ULL * 1024ULL);
    } else g_hddValid = false;

    if (dirExists("/mnt/usb0") && statvfs("/mnt/usb0", &vfs) == 0 && vfs.f_blocks > 0) {
        g_usbValid = true;
        g_usbTotalGB = ((uint64_t)vfs.f_blocks * vfs.f_frsize) / (1024ULL * 1024ULL * 1024ULL);
        g_usbFreeGB  = ((uint64_t)vfs.f_bavail * vfs.f_frsize) / (1024ULL * 1024ULL * 1024ULL);
    } else g_usbValid = false;

    // Firmware version (one-time lookup from ShellUI param.sfo)
    if (strcmp(g_fwVersion, "UNKNOWN") == 0) {
        uint32_t sysVer = 0;
        if (parseParamSfo("/system/vsh/app/NPXS20001/sce_sys/param.sfo", nullptr, 0, nullptr, 0, nullptr, 0, &sysVer) && sysVer != 0) {
            uint32_t major = (sysVer >> 24) & 0xFF;
            uint32_t minor = (sysVer >> 16) & 0xFF;
            snprintf(g_fwVersion, sizeof(g_fwVersion), "%X.%02X", major, minor);
        }
    }

    // CPU & SoC temperature dynamically via libkernel
    void *symCpu = nullptr, *symSoc = nullptr;
    sceKernelDlsym(0x2001, "sceKernelGetCpuTemperature", &symCpu);
    sceKernelDlsym(0x2001, "sceKernelGetSocSensorTemperature", &symSoc);
    if (symCpu) {
        int t = -1;
        if (((GetCpuTempFn)symCpu)(&t) == 0 && t > 0 && t < 150) g_cpuTempC = t;
    }
    if (symSoc) {
        int t = -1;
        if (((GetSocTempFn)symSoc)(0, &t) == 0 && t > 0 && t < 150) g_socTempC = t;
    }
}

static void findBestIconAndPic(const char* titleId, char* outIcon, size_t iconSz, char* outPic, size_t picSz) {
    char cand[256];
    const char* iconFmts[] = {
        "/data/nexora_icons/%s.png",
        "/user/appmeta/%s/icon0.png",
        "/user/appmeta/external/%s/icon0.png",
        "/system_data/priv/appmeta/%s/icon0.png",
        "/system_data/priv/appmeta/external/%s/icon0.png",
        "/user/app/%s/sce_sys/icon0.png",
        "/mnt/ext0/user/app/%s/sce_sys/icon0.png",
        "/user/appmeta/%s/icon0_00.png",
        "/user/appmeta/external/%s/icon0_00.png"
    };
    outIcon[0] = '\0';
    for (size_t i = 0; i < sizeof(iconFmts) / sizeof(iconFmts[0]); i++) {
        snprintf(cand, sizeof(cand), iconFmts[i], titleId);
        if (fileReadable(cand)) { snprintf(outIcon, iconSz, "%s", cand); break; }
    }

    const char* picFmts[] = {
        "/user/appmeta/%s/pic1.png",
        "/user/appmeta/external/%s/pic1.png",
        "/system_data/priv/appmeta/%s/pic1.png",
        "/user/app/%s/sce_sys/pic1.png",
        "/mnt/ext0/user/app/%s/sce_sys/pic1.png",
        "/user/appmeta/%s/pic0.png",
        "/user/appmeta/external/%s/pic0.png"
    };
    outPic[0] = '\0';
    for (size_t i = 0; i < sizeof(picFmts) / sizeof(picFmts[0]); i++) {
        snprintf(cand, sizeof(cand), picFmts[i], titleId);
        if (fileReadable(cand)) { snprintf(outPic, picSz, "%s", cand); break; }
    }
}

static int findGameIndex(const char* titleId) {
    for (int i = 0; i < g_gameCount; i++) {
        if (strcmp(g_games[i].titleId, titleId) == 0) return i;
    }
    return -1;
}

static void enrichGameMetadata(GameEntry* ge) {
    char sfoPath[256], titleBuf[128] = "", appVerBuf[24] = "", verBuf[24] = "";
    const char* baseSfoFmts[] = {
        "/system_data/priv/appmeta/%s/param.sfo",
        "/system_data/priv/appmeta/external/%s/param.sfo",
        "/user/appmeta/%s/param.sfo",
        "/user/appmeta/external/%s/param.sfo",
        "/user/app/%s/sce_sys/param.sfo",
        "/mnt/ext0/user/app/%s/sce_sys/param.sfo"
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
        "/system_data/priv/appmeta/patch/%s/param.sfo",
        "/user/patch/%s/sce_sys/param.sfo",
        "/mnt/ext0/user/patch/%s/sce_sys/param.sfo",
        "/system_data/priv/appmeta/external/patch/%s/param.sfo"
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
        if (!isLikelyTitleId(ent->d_name)) continue;
        if (findGameIndex(ent->d_name) >= 0) continue;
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

static void clearImageCaches() {
    if (g_iconTex) { SDL_DestroyTexture(g_iconTex); g_iconTex = nullptr; }
    if (g_picTex) { SDL_DestroyTexture(g_picTex); g_picTex = nullptr; }
    g_iconTexTitleId[0] = '\0';
    g_picTexTitleId[0] = '\0';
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
    g_listIndex = 0;
    g_scrollOffset = 0;
}

// ---------------------------------------------------------------------------
// Image loaders (icon0.png & pic1.png background)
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
// FULL SYSTEM ICON REPLACER + RESTORE ORIGINAL ICON (L2)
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
    uint8_t hdr[8];
    writeU32BE(hdr, len); memcpy(hdr + 4, type, 4);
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
    size_t rowBytes = (size_t)w * 4 + 1;
    size_t rawSize = rowBytes * (size_t)h;
    uint8_t* raw = (uint8_t*)malloc(rawSize);
    if (!raw) return false;
    for (int y = 0; y < h; y++) {
        raw[y * rowBytes] = 0;
        memcpy(raw + y * rowBytes + 1, rgba + (size_t)y * w * 4, (size_t)w * 4);
    }
    size_t numBlocks = (rawSize + 65534) / 65535;
    size_t zlibSize = 2 + numBlocks * 5 + rawSize + 4;
    uint8_t* zbuf = (uint8_t*)malloc(zlibSize);
    if (!zbuf) { free(raw); return false; }

    size_t pos = 0, rem = rawSize, srcPos = 0;
    zbuf[pos++] = 0x78; zbuf[pos++] = 0x01;
    while (rem > 0) {
        uint16_t bLen = (uint16_t)(rem > 65535 ? 65535 : rem);
        zbuf[pos++] = (rem <= 65535) ? 1 : 0;
        zbuf[pos++] = (uint8_t)(bLen & 0xFF);
        zbuf[pos++] = (uint8_t)((bLen >> 8) & 0xFF);
        uint16_t nLen = (uint16_t)(~bLen);
        zbuf[pos++] = (uint8_t)(nLen & 0xFF);
        zbuf[pos++] = (uint8_t)((nLen >> 8) & 0xFF);
        memcpy(zbuf + pos, raw + srcPos, bLen);
        pos += bLen; srcPos += bLen; rem -= bLen;
    }
    writeU32BE(zbuf + pos, adler32Calc(raw, rawSize)); pos += 4;
    free(raw);

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { free(zbuf); return false; }
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    bool ok = (write(fd, sig, 8) == 8);
    if (ok) {
        uint8_t ihdr[13];
        writeU32BE(ihdr, (uint32_t)w); writeU32BE(ihdr + 4, (uint32_t)h);
        ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
        ok = writePngChunk(fd, "IHDR", ihdr, 13);
    }
    if (ok) ok = writePngChunk(fd, "IDAT", zbuf, (uint32_t)pos);
    if (ok) ok = writePngChunk(fd, "IEND", nullptr, 0);
    close(fd); free(zbuf);
    return ok;
}

static uint16_t packRgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static bool saveRgbaAsDdsDxt1(const char* path, const uint8_t* rgba, int w, int h) {
    int bxCount = w / 4, byCount = h / 4;
    size_t dataSize = (size_t)bxCount * (size_t)byCount * 8;
    size_t totalSize = 128 + dataSize;
    uint8_t* out = (uint8_t*)calloc(1, totalSize);
    if (!out) return false;

    memcpy(out, "DDS ", 4);
    writeU32LE(out + 4, 124); writeU32LE(out + 8, 0x00081007U);
    writeU32LE(out + 12, (uint32_t)h); writeU32LE(out + 16, (uint32_t)w);
    writeU32LE(out + 20, (uint32_t)dataSize);
    writeU32LE(out + 76, 32); writeU32LE(out + 80, 0x4);
    memcpy(out + 84, "DXT1", 4); writeU32LE(out + 108, 0x1000);

    uint8_t* dst = out + 128;
    for (int by = 0; by < byCount; by++) {
        for (int bx = 0; bx < bxCount; bx++) {
            int minLum = 999999, maxLum = -1;
            uint8_t minC[3] = {0,0,0}, maxC[3] = {255,255,255};
            for (int py = 0; py < 4; py++) {
                for (int px = 0; px < 4; px++) {
                    const uint8_t* p = rgba + (size_t)((by * 4 + py) * w + (bx * 4 + px)) * 4;
                    int lum = p[0] * 299 + p[1] * 587 + p[2] * 114;
                    if (lum < minLum) { minLum = lum; minC[0] = p[0]; minC[1] = p[1]; minC[2] = p[2]; }
                    if (lum > maxLum) { maxLum = lum; maxC[0] = p[0]; maxC[1] = p[1]; maxC[2] = p[2]; }
                }
            }
            uint16_t c0 = packRgb565(maxC[0], maxC[1], maxC[2]);
            uint16_t c1 = packRgb565(minC[0], minC[1], minC[2]);
            if (c0 < c1) {
                uint16_t t = c0; c0 = c1; c1 = t;
                uint8_t tr = maxC[0], tg = maxC[1], tb = maxC[2];
                maxC[0] = minC[0]; maxC[1] = minC[1]; maxC[2] = minC[2];
                minC[0] = tr; minC[1] = tg; minC[2] = tb;
            }
            int pR[4] = {maxC[0], minC[0], (2 * maxC[0] + minC[0]) / 3, (maxC[0] + 2 * minC[0]) / 3};
            int pG[4] = {maxC[1], minC[1], (2 * maxC[1] + minC[1]) / 3, (maxC[1] + 2 * minC[1]) / 3};
            int pB[4] = {maxC[2], minC[2], (2 * maxC[2] + minC[2]) / 3, (maxC[2] + 2 * minC[2]) / 3};

            uint32_t indices = 0;
            for (int py = 0; py < 4; py++) {
                for (int px = 0; px < 4; px++) {
                    const uint8_t* p = rgba + (size_t)((by * 4 + py) * w + (bx * 4 + px)) * 4;
                    int bestIdx = 0, bestDist = 0x7FFFFFFF;
                    for (int k = 0; k < 4; k++) {
                        int dr = (int)p[0] - pR[k], dg = (int)p[1] - pG[k], db = (int)p[2] - pB[k];
                        int d = dr * dr + dg * dg + db * db;
                        if (d < bestDist) { bestDist = d; bestIdx = k; }
                    }
                    indices |= ((uint32_t)bestIdx << (2 * (py * 4 + px)));
                }
            }
            dst[0] = (uint8_t)(c0 & 0xFF); dst[1] = (uint8_t)((c0 >> 8) & 0xFF);
            dst[2] = (uint8_t)(c1 & 0xFF); dst[3] = (uint8_t)((c1 >> 8) & 0xFF);
            writeU32LE(dst + 4, indices);
            dst += 8;
        }
    }
    bool ok = writeAllBytes(path, out, totalSize);
    free(out);
    return ok;
}

static bool applyCustomIconToSystem(GameEntry* ge, const char* srcImagePath) {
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
        setToast("ERROR: UNSUPPORTED IMAGE", true, 5000);
        return false;
    }

    uint8_t* dstRgba = (uint8_t*)malloc((size_t)ICON_SIZE * ICON_SIZE * 4);
    if (!dstRgba) { stbi_image_free(srcPixels); setToast("ERROR: OUT OF MEMORY", true, 5000); return false; }
    for (int y = 0; y < ICON_SIZE; y++) {
        int sy = (y * sh) / ICON_SIZE;
        for (int x = 0; x < ICON_SIZE; x++) {
            int sx = (x * sw) / ICON_SIZE;
            memcpy(dstRgba + (size_t)(y * ICON_SIZE + x) * 4, srcPixels + (size_t)(sy * sw + sx) * 4, 4);
        }
    }
    stbi_image_free(srcPixels);

    // One-time backup of original system icon
    char backupDir[256], bkpPng[320], bkpDds[320], origPng[256], origDds[256];
    snprintf(backupDir, sizeof(backupDir), "%s/%s", ICON_BACKUP_DIR, ge->titleId);
    mkdirRecursive(backupDir);
    snprintf(bkpPng, sizeof(bkpPng), "%s/icon0.png", backupDir);
    snprintf(bkpDds, sizeof(bkpDds), "%s/icon0.dds", backupDir);
    snprintf(origPng, sizeof(origPng), "/user/appmeta/%s/icon0.png", ge->titleId);
    snprintf(origDds, sizeof(origDds), "/user/appmeta/%s/icon0.dds", ge->titleId);
    if (!fileReadable(bkpPng) && fileReadable(origPng)) copyFileBinary(origPng, bkpPng, nullptr);
    if (!fileReadable(bkpDds) && fileReadable(origDds)) copyFileBinary(origDds, bkpDds, nullptr);

    mkdirRecursive(CUSTOM_ICONS_DIR);
    char customPng[256];
    snprintf(customPng, sizeof(customPng), "%s/%s.png", CUSTOM_ICONS_DIR, ge->titleId);
    bool savedLocal = saveRgbaAsPng(customPng, dstRgba, ICON_SIZE, ICON_SIZE);

    const char* targetDirs[] = {
        "/user/appmeta/%s", "/user/appmeta/external/%s",
        "/system_data/priv/appmeta/%s", "/system_data/priv/appmeta/external/%s"
    };
    int replacedCount = 0;
    for (size_t i = 0; i < sizeof(targetDirs) / sizeof(targetDirs[0]); i++) {
        char dPath[256], tPng[320], tDds[320];
        snprintf(dPath, sizeof(dPath), targetDirs[i], ge->titleId);
        if (!dirExists(dPath)) continue;
        snprintf(tPng, sizeof(tPng), "%s/icon0.png", dPath);
        snprintf(tDds, sizeof(tDds), "%s/icon0.dds", dPath);
        if (saveRgbaAsPng(tPng, dstRgba, ICON_SIZE, ICON_SIZE) | saveRgbaAsDdsDxt1(tDds, dstRgba, ICON_SIZE, ICON_SIZE)) {
            replacedCount++;
        }
    }
    free(dstRgba);

    if (savedLocal || replacedCount > 0) {
        snprintf(ge->iconPath, sizeof(ge->iconPath), "%s", savedLocal ? customPng : origPng);
        ge->hasIcon = true;
        clearImageCaches();
        char msg[220];
        snprintf(msg, sizeof(msg), "ICON REPLACED (%d PATHS) - REBOOT PS4", replacedCount);
        setToast(msg, false, 6000);
        return true;
    }
    setToast("ERROR: FAILED TO WRITE ICON", true, 5000);
    return false;
}

static void restoreOriginalIcon(GameEntry* ge) {
    if (!ge) return;
    char bkpPng[320], bkpDds[320], customPng[256];
    snprintf(bkpPng, sizeof(bkpPng), "%s/%s/icon0.png", ICON_BACKUP_DIR, ge->titleId);
    snprintf(bkpDds, sizeof(bkpDds), "%s/%s/icon0.dds", ICON_BACKUP_DIR, ge->titleId);
    snprintf(customPng, sizeof(customPng), "%s/%s.png", CUSTOM_ICONS_DIR, ge->titleId);

    bool hasPng = fileReadable(bkpPng);
    bool hasDds = fileReadable(bkpDds);
    if (!hasPng && !hasDds) {
        setToast("NO ORIGINAL ICON BACKUP FOUND", true, 4500);
        return;
    }

    const char* targetDirs[] = {
        "/user/appmeta/%s", "/user/appmeta/external/%s",
        "/system_data/priv/appmeta/%s", "/system_data/priv/appmeta/external/%s"
    };
    int restored = 0;
    for (size_t i = 0; i < sizeof(targetDirs) / sizeof(targetDirs[0]); i++) {
        char dPath[256], tPng[320], tDds[320];
        snprintf(dPath, sizeof(dPath), targetDirs[i], ge->titleId);
        if (!dirExists(dPath)) continue;
        snprintf(tPng, sizeof(tPng), "%s/icon0.png", dPath);
        snprintf(tDds, sizeof(tDds), "%s/icon0.dds", dPath);
        bool ok = false;
        if (hasPng) ok |= copyFileBinary(bkpPng, tPng, nullptr);
        if (hasDds) ok |= copyFileBinary(bkpDds, tDds, nullptr);
        if (ok) restored++;
    }
    unlink(customPng);
    findBestIconAndPic(ge->titleId, ge->iconPath, sizeof(ge->iconPath), ge->picPath, sizeof(ge->picPath));
    ge->hasIcon = (ge->iconPath[0] != '\0');
    clearImageCaches();

    char msg[180];
    snprintf(msg, sizeof(msg), "ORIGINAL ICON RESTORED (%d PATHS) - REBOOT PS4", restored);
    setToast(msg, false, 5500);
}

// ---------------------------------------------------------------------------
// File Picker helpers (LEFT button)
// ---------------------------------------------------------------------------
static int compareFileItems(const void* a, const void* b) {
    const FileItem* fa = (const FileItem*)a;
    const FileItem* fb = (const FileItem*)b;
    if (strcmp(fa->name, "..") == 0) return -1;
    if (strcmp(fb->name, "..") == 0) return 1;
    if (fa->isDir != fb->isDir) return fa->isDir ? -1 : 1;
    return icaseCmp(fa->name, fb->name);
}

static void loadPickerDir(const char* path) {
    g_pickerCount = 0; g_pickerIndex = 0; g_pickerScroll = 0;
    snprintf(g_pickerDir, sizeof(g_pickerDir), "%s", path);
    if (strcmp(path, "/") != 0) {
        snprintf(g_pickerItems[g_pickerCount].name, sizeof(g_pickerItems[0].name), "..");
        g_pickerItems[g_pickerCount].isDir = true;
        g_pickerCount++;
    }
    DIR* dir = opendir(path);
    if (!dir) return;
    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr && g_pickerCount < MAX_PICKER_ITEMS) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char full[640];
        if (strcmp(path, "/") == 0) snprintf(full, sizeof(full), "/%s", ent->d_name);
        else snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            snprintf(g_pickerItems[g_pickerCount].name, sizeof(g_pickerItems[0].name), "%s", ent->d_name);
            g_pickerItems[g_pickerCount].isDir = true; g_pickerCount++;
        } else if (S_ISREG(st.st_mode) && isImageFileName(ent->d_name)) {
            snprintf(g_pickerItems[g_pickerCount].name, sizeof(g_pickerItems[0].name), "%s", ent->d_name);
            g_pickerItems[g_pickerCount].isDir = false; g_pickerCount++;
        }
    }
    closedir(dir);
    if (g_pickerCount > 1) qsort(g_pickerItems, g_pickerCount, sizeof(FileItem), compareFileItems);
}

static void openFilePickerForGame(int gameIdx, AppScreen returnScreen) {
    g_pickerGameIdx = gameIdx; g_pickerReturnScreen = returnScreen;
    g_screen = SCREEN_FILE_PICKER;
    if (dirExists("/mnt/usb0")) loadPickerDir("/mnt/usb0");
    else loadPickerDir("/data");
}

// ---------------------------------------------------------------------------
// REAL ACTIONS: Launch (X), Backup Save (TRI), Backup ALL (R3 / TRI in SYS), Restore Save (R2)
// ---------------------------------------------------------------------------
static void launchSelectedGame(const GameEntry* ge) {
    if (!ge) return;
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

    const char* argv[] = { nullptr };
    int32_t ret = -1;
    if (symLaunchSys) ret = ((LncLaunchFn)symLaunchSys)(ge->titleId, argv, &param);
    if ((ret < 0 || ((uint32_t)ret & 0x80000000U)) && symLaunchLnc) ret = ((LncLaunchFn)symLaunchLnc)(ge->titleId, argv, &param);

    char msg[160];
    if (ret < 0 || ((uint32_t)ret & 0x80000000U)) {
        snprintf(msg, sizeof(msg), "LAUNCH %s FAILED: 0X%08X", ge->titleId, (unsigned int)ret);
        setToast(msg, true, 5500);
    } else {
        snprintf(msg, sizeof(msg), "LAUNCHING %s...", ge->titleId);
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
            char dst[384];
            snprintf(dst, sizeof(dst), "%s/%s/savedata", internalDst, userEnt->d_name);
            copyDirRecursive(srcSave, dst, outIntFiles, outIntBytes, 0);
            if (hasUsb) {
                snprintf(dst, sizeof(dst), "%s/%s/savedata", usbDst, userEnt->d_name);
                copyDirRecursive(srcSave, dst, outUsbFiles, nullptr, 0);
            }
        }
        if (dirExists(srcMeta)) {
            char dst[384];
            snprintf(dst, sizeof(dst), "%s/%s/savedata_meta", internalDst, userEnt->d_name);
            copyDirRecursive(srcMeta, dst, outIntFiles, outIntBytes, 0);
            if (hasUsb) {
                snprintf(dst, sizeof(dst), "%s/%s/savedata_meta", usbDst, userEnt->d_name);
                copyDirRecursive(srcMeta, dst, outUsbFiles, nullptr, 0);
            }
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
    int totalGamesWithSaves = 0, totalFiles = 0, totalUsbFiles = 0;
    uint64_t totalBytes = 0;
    for (int i = 0; i < g_gameCount; i++) {
        int before = totalFiles;
        backupSingleGameSaves(g_games[i].titleId, &totalFiles, &totalBytes, &totalUsbFiles);
        if (totalFiles > before) totalGamesWithSaves++;
    }
    char msg[220];
    if (totalFiles == 0) setToast("NO GAME SAVES FOUND TO BACKUP", true, 5000);
    else {
        uint64_t kb = (totalBytes + 1023) / 1024;
        snprintf(msg, sizeof(msg), "ALL BACKUP: %d GAMES, %d FILES (%llu KB)%s", totalGamesWithSaves, totalFiles, (unsigned long long)kb, totalUsbFiles > 0 ? " + USB0" : "");
        setToast(msg, false, 6500);
    }
}

static void restoreSelectedGameSaves(const GameEntry* ge) {
    if (!ge) return;
    char usbSrc[256], intSrc[256], srcRoot[256];
    snprintf(usbSrc, sizeof(usbSrc), "%s/%s", SAVE_BACKUP_USB, ge->titleId);
    snprintf(intSrc, sizeof(intSrc), "%s/%s", SAVE_BACKUP_INTERNAL, ge->titleId);
    bool fromUsb = false;
    if (dirExists(usbSrc)) { snprintf(srcRoot, sizeof(srcRoot), "%s", usbSrc); fromUsb = true; }
    else if (dirExists(intSrc)) snprintf(srcRoot, sizeof(srcRoot), "%s", intSrc);
    else {
        char msg[160]; snprintf(msg, sizeof(msg), "NO SAVE BACKUP FOUND FOR %s", ge->titleId);
        setToast(msg, true, 5000); return;
    }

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
            char dstSave[384];
            snprintf(dstSave, sizeof(dstSave), "/user/home/%s/savedata/%s", userEnt->d_name, ge->titleId);
            copyDirRecursive(bkpSave, dstSave, &filesRestored, &bytesRestored, 0);
        }
        if (dirExists(bkpMeta)) {
            char dstMeta[384];
            snprintf(dstMeta, sizeof(dstMeta), "/user/home/%s/savedata_meta/user/%s", userEnt->d_name, ge->titleId);
            copyDirRecursive(bkpMeta, dstMeta, &filesRestored, &bytesRestored, 0);
        }
    }
    closedir(dir);

    char msg[220];
    if (filesRestored == 0) setToast("BACKUP FOLDER IS EMPTY", true, 5000);
    else {
        uint64_t kb = (bytesRestored + 1023) / 1024;
        snprintf(msg, sizeof(msg), "RESTORED %d FILES (%llu KB) FROM %s", filesRestored, (unsigned long long)kb, fromUsb ? "USB0" : "/DATA");
        setToast(msg, false, 6000);
    }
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
    int ia = *(const int*)a, ib = *(const int*)b;
    const GameEntry* ga = &g_games[ia];
    const GameEntry* gb = &g_games[ib];
    if (g_sortMode == SORT_NAME) return icaseCmp(ga->title, gb->title);
    if (g_sortMode == SORT_VERSION) {
        int vc = strcmp(gb->version, ga->version);
        return (vc != 0) ? vc : strcmp(ga->titleId, gb->titleId);
    }
    if (g_sortMode == SORT_FAV_FIRST) {
        if (ga->isFavorite != gb->isFavorite) return ga->isFavorite ? -1 : 1;
        return icaseCmp(ga->title, gb->title);
    }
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
    drawRect(0, 0, SCREEN_W, SCREEN_H, 10, 16, 28);
    drawRect(0, 0, SCREEN_W, 118, 15, 24, 42);
    drawRect(0, 118, SCREEN_W, 3, 0, 210, 255);
    drawText("NEXORA", 60, 28, 5, 0, 220, 255);
    drawText("GAME STUDIO", 258, 42, 3, 210, 225, 245);
    drawText(subtitle, 60, 82, 2, 140, 175, 215);
    char statBuf[96];
    snprintf(statBuf, sizeof(statBuf), "GAMES: %d   FAV: %d", g_gameCount, g_favCount);
    drawText(statBuf, 1460, 46, 3, 190, 220, 245);
}

static void renderFooter(const char* hints) {
    drawRect(0, SCREEN_H - 76, SCREEN_W, 76, 12, 19, 34);
    drawRect(0, SCREEN_H - 76, SCREEN_W, 2, 45, 85, 130);
    drawText(hints, 48, SCREEN_H - 48, 2, 190, 220, 245);
    if (g_toastText[0] != '\0' && SDL_GetTicks() < g_toastExpireMs) {
        int bx = 60, by = SCREEN_H - 148, bw = SCREEN_W - 120, bh = 58;
        drawRect(bx, by, bw, bh, g_toastIsError ? 95 : 18, g_toastIsError ? 26 : 72, g_toastIsError ? 32 : 60);
        drawBorder(bx, by, bw, bh, g_toastIsError ? 255 : 50, g_toastIsError ? 100 : 240, g_toastIsError ? 110 : 180);
        drawTextClipped(g_toastText, bx + 24, by + 19, 3, 76, 255, 255, 255);
    }
}

static void renderHome() {
    refreshSystemStats(false);
    renderHeader("YOUR CONSOLE COMPANION");
    drawText("WELCOME BACK", 60, 180, 3, 0, 210, 255);
    drawText("YOUR GAMES. YOUR SPACE.", 60, 228, 6, 240, 245, 255);

    const char* titles[3] = {"GAME LIBRARY", "FAVORITES", "SYSTEM INFO"};
    const char* tags[3]   = {"01 LIBRARY", "02 FAVORITES", "03 SYSTEM"};
    const char* descs[3]  = {"LAUNCH, SAVES, SORT & ICONS", "KEEP YOUR FAVORITE TITLES CLOSE", "TEMP, STORAGE, FW & BACKUP ALL"};
    int cardW = 540, cardH = 310, gap = 45, startX = 60, startY = 340;
    for (int i = 0; i < 3; i++) {
        int cx = startX + i * (cardW + gap);
        bool sel = (g_homeIndex == i);
        drawRect(cx, startY, cardW, cardH, sel ? 26 : 18, sel ? 48 : 30, sel ? 82 : 52);
        drawBorder(cx, startY, cardW, cardH, sel ? 0 : 60, sel ? 225 : 95, sel ? 255 : 140);
        if (sel) drawRect(cx, startY, cardW, 8, 0, 225, 255);
        drawText(tags[i], cx + 32, startY + 38, 2, 0, 215, 255);
        drawText(titles[i], cx + 32, startY + 95, 4, 245, 248, 255);
        drawText(descs[i], cx + 32, startY + 175, 2, 165, 190, 220);
    }

    drawRect(60, 720, SCREEN_W - 120, 170, 16, 26, 46);
    drawBorder(60, 720, SCREEN_W - 120, 170, 45, 85, 130);
    drawText("QUICK STATUS", 95, 748, 3, 0, 215, 255);
    char st1[96], st2[128], st3[128];
    snprintf(st1, sizeof(st1), "UNJAIL: %s   FW: %s", g_unjailStatus == 0 ? "OK" : "FAIL", g_fwVersion);
    if (g_cpuTempC > 0) snprintf(st2, sizeof(st2), "CPU: %dC   GAMES: %d", g_cpuTempC, g_gameCount);
    else snprintf(st2, sizeof(st2), "GAMES: %d   SFO: %d   ICONS: %d", g_gameCount, g_sfoOkCount, g_iconsFoundCount);
    if (g_hddValid) snprintf(st3, sizeof(st3), "HDD FREE: %llu / %llu GB", (unsigned long long)g_hddFreeGB, (unsigned long long)g_hddTotalGB);
    else snprintf(st3, sizeof(st3), "USB0: %s", g_usbValid ? "MOUNTED" : "NONE");
    drawText(st1, 95, 808, 3, g_unjailStatus == 0 ? 70 : 255, g_unjailStatus == 0 ? 240 : 120, g_unjailStatus == 0 ? 165 : 120);
    drawText(st2, 660, 808, 3, 220, 235, 250);
    drawText(st3, 1290, 808, 3, 110, 240, 185);
    renderFooter("X OPEN   R3 BACKUP ALL SAVES   R1/L1 RESCAN   OPTIONS EXIT");
}

static void renderListScreen(bool onlyFavs) {
    char sub[128];
    snprintf(sub, sizeof(sub), "%s   |   SORT: %s   |   FILTER: %s", onlyFavs ? "FAVORITES" : "GAME LIBRARY", sortModeName(), filterModeName());
    renderHeader(sub);

    int indices[MAX_GAMES];
    int total = buildFilteredIndices(indices, MAX_GAMES, onlyFavs);
    if (g_listIndex >= total) g_listIndex = total > 0 ? total - 1 : 0;
    if (g_listIndex < 0) g_listIndex = 0;

    int visibleRows = 9;
    if (g_listIndex < g_scrollOffset) g_scrollOffset = g_listIndex;
    if (g_listIndex >= g_scrollOffset + visibleRows) g_scrollOffset = g_listIndex - visibleRows + 1;

    int lx = 60, ly = 155, lw = 1130, lh = 810;
    int rx = 1220, ry = 155, rw = 640, rh = 810;
    drawRect(lx, ly, lw, lh, 15, 24, 42); drawBorder(lx, ly, lw, lh, 45, 85, 130);
    drawRect(rx, ry, rw, rh, 15, 24, 42);

    if (total == 0) {
        drawBorder(rx, ry, rw, rh, 45, 85, 130);
        drawText(onlyFavs ? "NO FAVORITE GAMES MATCH" : "NO GAMES MATCH FILTER", lx + 40, ly + 80, 4, 255, 165, 110);
        drawText("PRESS L3 TO CHANGE FILTER OR R1 TO RESCAN", lx + 40, ly + 150, 2, 180, 205, 235);
    } else {
        int rowH = 82;
        for (int i = 0; i < visibleRows; i++) {
            int pos = g_scrollOffset + i;
            if (pos >= total) break;
            const GameEntry* ge = &g_games[indices[pos]];
            bool sel = (pos == g_listIndex);
            int ryRow = ly + 22 + i * rowH;
            drawRect(lx + 18, ryRow, lw - 36, rowH - 8, sel ? 28 : 20, sel ? 62 : 34, sel ? 105 : 58);
            if (sel) drawRect(lx + 18, ryRow, 8, rowH - 8, 0, 225, 255);
            char label[128];
            snprintf(label, sizeof(label), "%s%s", ge->isFavorite ? "* " : "", ge->title);
            drawTextClipped(label, lx + 42, ryRow + 14, 3, 38, 245, 248, 255);
            char subLine[64];
            snprintf(subLine, sizeof(subLine), "%s  [%s]", ge->titleId, ge->isExternal ? "EXT" : "INT");
            drawText(subLine, lx + 42, ryRow + 48, 2, 0, 210, 255);
            drawText(ge->version, lx + 960, ryRow + 28, 3, 120, 245, 185);
        }

        // Right panel with subtle pic1.png background
        GameEntry* selGe = &g_games[indices[g_listIndex]];
        SDL_Texture* pic = getPicTextureForGame(selGe);
        if (pic) {
            SDL_Rect bgDst = {rx + 2, ry + 2, rw - 4, rh - 4};
            SDL_RenderCopy(g_renderer, pic, nullptr, &bgDst);
            drawRect(rx + 2, ry + 2, rw - 4, rh - 4, 10, 16, 28, 195);
        }
        drawBorder(rx, ry, rw, rh, 45, 85, 130);

        drawText("GAME DETAILS", rx + 30, ry + 24, 3, 0, 220, 255);
        int ix = rx + 30, iy = ry + 72, iw = 230, ih = 230;
        drawRect(ix, iy, iw, ih, 10, 16, 28); drawBorder(ix, iy, iw, ih, 70, 110, 160);
        SDL_Texture* tex = getIconTextureForGame(selGe);
        if (tex) { SDL_Rect dst = {ix + 2, iy + 2, iw - 4, ih - 4}; SDL_RenderCopy(g_renderer, tex, nullptr, &dst); }
        else drawTextClipped(g_iconStatus, ix + 30, iy + 104, 3, 10, 160, 185, 215);

        drawText("VERSION", rx + 286, ry + 84, 2, 145, 175, 210);
        drawText(selGe->version, rx + 286, ry + 112, 4, 80, 245, 175);

        char szBuf[48];
        formatSize(computeGameSize(selGe), szBuf, sizeof(szBuf));
        drawText("SIZE", rx + 286, ry + 174, 2, 145, 175, 210);
        drawText(szBuf, rx + 286, ry + 202, 3, 240, 245, 255);

        drawText("FAVORITE", rx + 286, ry + 252, 2, 145, 175, 210);
        drawText(selGe->isFavorite ? "YES" : "NO", rx + 286, ry + 280, 3, selGe->isFavorite ? 255 : 185, selGe->isFavorite ? 215 : 200, selGe->isFavorite ? 75 : 220);

        drawText("TITLE", rx + 30, ry + 332, 2, 145, 175, 210);
        drawTextClipped(selGe->title, rx + 30, ry + 360, 3, 28, 245, 248, 255);
        drawText("TITLE ID", rx + 30, ry + 416, 2, 145, 175, 210);
        drawText(selGe->titleId, rx + 30, ry + 444, 4, 0, 220, 255);
        drawText("STORAGE", rx + 30, ry + 506, 2, 145, 175, 210);
        drawText(selGe->isExternal ? "EXTERNAL (EXT0)" : "INTERNAL HDD", rx + 30, ry + 534, 2, 210, 225, 245);
        drawText("SAVE PATH", rx + 30, ry + 576, 2, 145, 175, 210);
        char saveHint[96]; snprintf(saveHint, sizeof(saveHint), "/DATA/NEXORA_SAVES/%s", selGe->titleId);
        drawTextClipped(saveHint, rx + 30, ry + 604, 2, 38, 210, 225, 245);

        drawRect(rx + 24, ry + 658, rw - 48, 126, 18, 32, 56, 230);
        drawBorder(rx + 24, ry + 658, rw - 48, 126, 0, 200, 255);
        drawText("X: LAUNCH     TRI: BACKUP SAVE", rx + 42, ry + 676, 2, 240, 248, 255);
        drawText("R2: RESTORE   L2: RESET ICON", rx + 42, ry + 706, 2, 130, 245, 195);
        drawText("LEFT: SET ICON  SQ: FAV  RIGHT: SORT", rx + 42, ry + 736, 2, 255, 220, 120);
        drawText("L3: FILTER    R3: BACKUP ALL SAVES", rx + 42, ry + 762, 2, 190, 220, 245);
    }

    renderFooter("X LAUNCH  TRI SAVE  R2 RESTORE  LEFT ICON  L2 RESET  RIGHT SORT  L3 FILTER  O BACK");
}

static void renderFilePicker() {
    renderHeader("SELECT IMAGE TO REPLACE GAME ICON");
    char info[160];
    if (g_pickerGameIdx >= 0 && g_pickerGameIdx < g_gameCount) {
        snprintf(info, sizeof(info), "TARGET: %s (%s)   DIR: %s", g_games[g_pickerGameIdx].title, g_games[g_pickerGameIdx].titleId, g_pickerDir);
    } else snprintf(info, sizeof(info), "DIR: %s", g_pickerDir);
    drawTextClipped(info, 60, 142, 2, 95, 0, 220, 255);

    int bx = 60, by = 180, bw = SCREEN_W - 120, bh = 790;
    drawRect(bx, by, bw, bh, 15, 24, 42); drawBorder(bx, by, bw, bh, 45, 85, 130);

    int visible = 10;
    if (g_pickerIndex < g_pickerScroll) g_pickerScroll = g_pickerIndex;
    if (g_pickerIndex >= g_pickerScroll + visible) g_pickerScroll = g_pickerIndex - visible + 1;

    if (g_pickerCount == 0) drawText("NO FOLDERS OR IMAGES FOUND IN THIS PATH", bx + 40, by + 60, 3, 255, 175, 110);
    else {
        int rowH = 74;
        for (int i = 0; i < visible; i++) {
            int pos = g_pickerScroll + i;
            if (pos >= g_pickerCount) break;
            const FileItem* item = &g_pickerItems[pos];
            bool sel = (pos == g_pickerIndex);
            int ryRow = by + 20 + i * rowH;
            drawRect(bx + 20, ryRow, bw - 40, rowH - 8, sel ? 28 : 20, sel ? 62 : 34, sel ? 105 : 58);
            if (sel) drawRect(bx + 20, ryRow, 8, rowH - 8, 0, 225, 255);
            char line[160]; snprintf(line, sizeof(line), "%s %s", item->isDir ? "[DIR]" : "[IMG]", item->name);
            drawTextClipped(line, bx + 44, ryRow + 20, 3, 72, item->isDir ? 255 : 140, item->isDir ? 225 : 245, item->isDir ? 120 : 195);
        }
    }
    renderFooter("X OPEN/APPLY IMAGE   SQUARE SWITCH USB0/DATA   O CANCEL");
}

static void renderSystemInfo() {
    refreshSystemStats(false);
    renderHeader("SYSTEM, STORAGE & DIAGNOSTICS");

    drawRect(60, 160, 880, 775, 15, 24, 42); drawBorder(60, 160, 880, 775, 45, 85, 130);
    drawText("CONSOLE & STORAGE", 100, 198, 4, 0, 220, 255);
    char b[160];
    snprintf(b, sizeof(b), "UNJAIL: %d (%s)   FW: %s", g_unjailStatus, g_unjailStatus == 0 ? "OK" : "FAIL", g_fwVersion);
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

    snprintf(b, sizeof(b), "GAMES: %d   SFO OK: %d   ICONS: %d", g_gameCount, g_sfoOkCount, g_iconsFoundCount);
    drawText(b, 100, 592, 3, 240, 245, 255);
    snprintf(b, sizeof(b), "DIRS SCANNED: %d", g_dirsScanned);
    drawText(b, 100, 652, 3, 210, 225, 245);
    snprintf(b, sizeof(b), "PRIMARY: %s", g_primaryPath);
    drawTextClipped(b, 100, 712, 2, 50, 185, 210, 235);

    drawRect(100, 782, 790, 96, 22, 52, 72); drawBorder(100, 782, 790, 96, 0, 220, 255);
    drawText("PRESS TRIANGLE (OR R3) TO BACKUP", 130, 804, 3, 255, 255, 255);
    drawText("ALL GAME SAVES -> /DATA & USB0", 130, 842, 2, 120, 245, 185);

    drawRect(980, 160, 880, 775, 15, 24, 42); drawBorder(980, 160, 880, 775, 45, 85, 130);
    drawText("DUALSHOCK 4 LIVE STATE", 1020, 198, 4, 0, 220, 255);
    snprintf(b, sizeof(b), "PAD HANDLE: %d   USER: %d", g_padHandle, g_userId); drawText(b, 1020, 274, 3, 240, 245, 255);
    snprintf(b, sizeof(b), "CONNECTED: %s", g_padState.connected ? "YES" : "NO");
    drawText(b, 1020, 338, 3, g_padState.connected ? 70 : 255, g_padState.connected ? 240 : 110, g_padState.connected ? 165 : 110);
    snprintf(b, sizeof(b), "BUTTONS: 0X%08X", g_padState.buttons); drawText(b, 1020, 402, 3, 0, 220, 255);
    snprintf(b, sizeof(b), "L-STICK: X=%d Y=%d", g_padState.leftStick.x, g_padState.leftStick.y); drawText(b, 1020, 466, 3, 210, 225, 245);
    snprintf(b, sizeof(b), "R-STICK: X=%d Y=%d", g_padState.rightStick.x, g_padState.rightStick.y); drawText(b, 1020, 530, 3, 210, 225, 245);
    snprintf(b, sizeof(b), "TRIGGERS: L2=%d R2=%d", g_padState.analogButtons.l2, g_padState.analogButtons.r2); drawText(b, 1020, 594, 3, 210, 225, 245);

    renderFooter("TRIANGLE BACKUP ALL SAVES   R1/L1 RESCAN   O BACK   OPTIONS EXIT");
}

// ---------------------------------------------------------------------------
// Input handling
// ---------------------------------------------------------------------------
static void handleInput() {
    if (g_padHandle < 0) return;
    if (scePadReadState(g_padHandle, &g_padState) != 0) return;

    uint32_t curr = g_padState.buttons;
    uint32_t pressed = curr & (~g_prevButtons);
    g_prevButtons = curr;

    if (pressed & ORBIS_PAD_BUTTON_OPTIONS) { g_running = false; return; }

    if (g_screen == SCREEN_FILE_PICKER) {
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) { g_screen = g_pickerReturnScreen; return; }
        if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            if (strncmp(g_pickerDir, "/mnt/usb0", 9) == 0) loadPickerDir("/data");
            else if (dirExists("/mnt/usb0")) loadPickerDir("/mnt/usb0");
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
                    char parent[512];
                    snprintf(parent, sizeof(parent), "%s", g_pickerDir);
                    char* slash = strrchr(parent, '/');
                    if (slash && slash != parent) *slash = '\0';
                    else strcpy(parent, "/");
                    loadPickerDir(parent);
                } else {
                    char nextDir[640];
                    if (strcmp(g_pickerDir, "/") == 0) snprintf(nextDir, sizeof(nextDir), "/%s", item->name);
                    else snprintf(nextDir, sizeof(nextDir), "%s/%s", g_pickerDir, item->name);
                    loadPickerDir(nextDir);
                }
            } else if (g_pickerGameIdx >= 0 && g_pickerGameIdx < g_gameCount) {
                char imgPath[640];
                if (strcmp(g_pickerDir, "/") == 0) snprintf(imgPath, sizeof(imgPath), "/%s", item->name);
                else snprintf(imgPath, sizeof(imgPath), "%s/%s", g_pickerDir, item->name);
                applyCustomIconToSystem(&g_games[g_pickerGameIdx], imgPath);
                g_screen = g_pickerReturnScreen;
            }
        }
        return;
    }

    if (pressed & ORBIS_PAD_BUTTON_R3) { exportAllGamesSaves(); return; }
    if (pressed & (ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_L1)) {
        scanAllGames(); refreshSystemStats(true);
        setToast("LIBRARY & STATS REFRESHED", false, 2500); return;
    }

    if (g_screen == SCREEN_HOME) {
        if (pressed & ORBIS_PAD_BUTTON_LEFT) g_homeIndex = (g_homeIndex + 2) % 3;
        else if (pressed & ORBIS_PAD_BUTTON_RIGHT) g_homeIndex = (g_homeIndex + 1) % 3;
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            g_listIndex = 0; g_scrollOffset = 0;
            if (g_homeIndex == 0) g_screen = SCREEN_LIBRARY;
            else if (g_homeIndex == 1) g_screen = SCREEN_FAVORITES;
            else g_screen = SCREEN_SYSTEM;
        }
    } else if (g_screen == SCREEN_LIBRARY || g_screen == SCREEN_FAVORITES) {
        bool onlyFavs = (g_screen == SCREEN_FAVORITES);
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) { g_screen = SCREEN_HOME; return; }
        if (pressed & ORBIS_PAD_BUTTON_RIGHT) {
            g_sortMode = (SortMode)((g_sortMode + 1) % 4);
            char msg[96]; snprintf(msg, sizeof(msg), "SORT: %s", sortModeName());
            setToast(msg, false, 2000); return;
        }
        if (pressed & ORBIS_PAD_BUTTON_L3) {
            g_filterMode = (FilterMode)((g_filterMode + 1) % 3);
            g_listIndex = 0; g_scrollOffset = 0;
            char msg[96]; snprintf(msg, sizeof(msg), "FILTER: %s", filterModeName());
            setToast(msg, false, 2000); return;
        }

        int indices[MAX_GAMES];
        int total = buildFilteredIndices(indices, MAX_GAMES, onlyFavs);
        if (total == 0) return;

        if (pressed & ORBIS_PAD_BUTTON_UP) g_listIndex = (g_listIndex > 0) ? g_listIndex - 1 : total - 1;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN) g_listIndex = (g_listIndex + 1 < total) ? g_listIndex + 1 : 0;
        else if (pressed & ORBIS_PAD_BUTTON_LEFT) openFilePickerForGame(indices[g_listIndex], g_screen);
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) launchSelectedGame(&g_games[indices[g_listIndex]]);
        else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) exportSelectedGameSaves(&g_games[indices[g_listIndex]]);
        else if (pressed & ORBIS_PAD_BUTTON_R2) restoreSelectedGameSaves(&g_games[indices[g_listIndex]]);
        else if (pressed & ORBIS_PAD_BUTTON_L2) restoreOriginalIcon(&g_games[indices[g_listIndex]]);
        else if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            const GameEntry* ge = &g_games[indices[g_listIndex]];
            bool added = toggleFavoriteId(ge->titleId);
            char msg[128]; snprintf(msg, sizeof(msg), "%s %s", added ? "ADDED TO FAVORITES:" : "REMOVED FROM FAVORITES:", ge->titleId);
            setToast(msg, false, 2800);
        }
    } else if (g_screen == SCREEN_SYSTEM) {
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) g_screen = SCREEN_HOME;
        else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) exportAllGamesSaves();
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

    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
    g_window = SDL_CreateWindow("NEXORA GAME STUDIO", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
    if (!g_window) { SDL_Quit(); return 1; }
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, 0);
    if (!g_renderer) { SDL_DestroyWindow(g_window); SDL_Quit(); return 1; }

    scanAllGames();
    refreshSystemStats(true);

    while (g_running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) g_running = false;
        }
        handleInput();
        if (g_screen == SCREEN_HOME) renderHome();
        else if (g_screen == SCREEN_LIBRARY) renderListScreen(false);
        else if (g_screen == SCREEN_FAVORITES) renderListScreen(true);
        else if (g_screen == SCREEN_FILE_PICKER) renderFilePicker();
        else renderSystemInfo();
        SDL_RenderPresent(g_renderer);
        SDL_Delay(16);
    }

    clearImageCaches();
    if (g_padHandle >= 0) scePadClose(g_padHandle);
    SDL_DestroyRenderer(g_renderer);
    SDL_DestroyWindow(g_window);
    SDL_Quit();
    return 0;
}
