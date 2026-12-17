#include <SDL2/SDL.h>
#include <orbis/UserService.h>
#include <orbis/Pad.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>

extern "C" {
#include "jailbreak.h"
}

// ============================================================
// Constants & Data Structures
// ============================================================
static const int SCREEN_W = 1920;
static const int SCREEN_H = 1080;
static const int MAX_GAMES = 256;
static const int VISIBLE_ROWS = 9;
static const char* FAV_FILE = "/data/nexora_favorites.txt";

enum Screen {
    SCR_HOME = 0,
    SCR_LIBRARY = 1,
    SCR_FAVORITES = 2,
    SCR_SYSTEM = 3
};

struct GameEntry {
    char titleId[16];
    char title[64];
    char version[16];
    char category[8];
    char sourcePath[128];
    bool favorite;
};

static GameEntry g_games[MAX_GAMES];
static int g_gameCount = 0;
static int g_favIndices[MAX_GAMES];
static int g_favCount = 0;
static char g_lastScanSource[64] = "NONE";
static int g_scannedDirs = 0;
static int g_unjailStatus = -99;

// ============================================================
// Sandbox Escape via libjbc
// ============================================================
static int tryUnjail() {
    struct jbc_cred cr;
    if (jbc_get_cred(&cr) != 0) return -1;
    if (jbc_jailbreak_cred(&cr) != 0) return -2;
    cr.jdir = 0;
    cr.sceProcType = 0x3800000000000010ULL;
    cr.sonyCred = 0x40001c0000000000ULL;
    cr.sceProcCap = 0x900000000000ff00ULL;
    if (jbc_set_cred(&cr) != 0) return -3;
    return 0;
}

// ============================================================
// 5x7 Crisp Bitmap Font
// ============================================================
static void getGlyph5x7(char c, uint8_t out[7]) {
    for (int i = 0; i < 7; ++i) out[i] = 0;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);

    switch (c) {
        case 'A': out[0]=0x0E; out[1]=0x11; out[2]=0x11; out[3]=0x1F; out[4]=0x11; out[5]=0x11; out[6]=0x11; break;
        case 'B': out[0]=0x1E; out[1]=0x11; out[2]=0x11; out[3]=0x1E; out[4]=0x11; out[5]=0x11; out[6]=0x1E; break;
        case 'C': out[0]=0x0E; out[1]=0x11; out[2]=0x10; out[3]=0x10; out[4]=0x10; out[5]=0x11; out[6]=0x0E; break;
        case 'D': out[0]=0x1C; out[1]=0x12; out[2]=0x11; out[3]=0x11; out[4]=0x11; out[5]=0x12; out[6]=0x1C; break;
        case 'E': out[0]=0x1F; out[1]=0x10; out[2]=0x10; out[3]=0x1E; out[4]=0x10; out[5]=0x10; out[6]=0x1F; break;
        case 'F': out[0]=0x1F; out[1]=0x10; out[2]=0x10; out[3]=0x1E; out[4]=0x10; out[5]=0x10; out[6]=0x10; break;
        case 'G': out[0]=0x0E; out[1]=0x11; out[2]=0x10; out[3]=0x17; out[4]=0x11; out[5]=0x11; out[6]=0x0F; break;
        case 'H': out[0]=0x11; out[1]=0x11; out[2]=0x11; out[3]=0x1F; out[4]=0x11; out[5]=0x11; out[6]=0x11; break;
        case 'I': out[0]=0x0E; out[1]=0x04; out[2]=0x04; out[3]=0x04; out[4]=0x04; out[5]=0x04; out[6]=0x0E; break;
        case 'J': out[0]=0x07; out[1]=0x02; out[2]=0x02; out[3]=0x02; out[4]=0x12; out[5]=0x12; out[6]=0x0C; break;
        case 'K': out[0]=0x11; out[1]=0x12; out[2]=0x14; out[3]=0x18; out[4]=0x14; out[5]=0x12; out[6]=0x11; break;
        case 'L': out[0]=0x10; out[1]=0x10; out[2]=0x10; out[3]=0x10; out[4]=0x10; out[5]=0x10; out[6]=0x1F; break;
        case 'M': out[0]=0x11; out[1]=0x1B; out[2]=0x15; out[3]=0x15; out[4]=0x11; out[5]=0x11; out[6]=0x11; break;
        case 'N': out[0]=0x11; out[1]=0x19; out[2]=0x15; out[3]=0x13; out[4]=0x11; out[5]=0x11; out[6]=0x11; break;
        case 'O': out[0]=0x0E; out[1]=0x11; out[2]=0x11; out[3]=0x11; out[4]=0x11; out[5]=0x11; out[6]=0x0E; break;
        case 'P': out[0]=0x1E; out[1]=0x11; out[2]=0x11; out[3]=0x1E; out[4]=0x10; out[5]=0x10; out[6]=0x10; break;
        case 'Q': out[0]=0x0E; out[1]=0x11; out[2]=0x11; out[3]=0x11; out[4]=0x15; out[5]=0x12; out[6]=0x0D; break;
        case 'R': out[0]=0x1E; out[1]=0x11; out[2]=0x11; out[3]=0x1E; out[4]=0x14; out[5]=0x12; out[6]=0x11; break;
        case 'S': out[0]=0x0F; out[1]=0x10; out[2]=0x10; out[3]=0x0E; out[4]=0x01; out[5]=0x01; out[6]=0x1E; break;
        case 'T': out[0]=0x1F; out[1]=0x04; out[2]=0x04; out[3]=0x04; out[4]=0x04; out[5]=0x04; out[6]=0x04; break;
        case 'U': out[0]=0x11; out[1]=0x11; out[2]=0x11; out[3]=0x11; out[4]=0x11; out[5]=0x11; out[6]=0x0E; break;
        case 'V': out[0]=0x11; out[1]=0x11; out[2]=0x11; out[3]=0x11; out[4]=0x11; out[5]=0x0A; out[6]=0x04; break;
        case 'W': out[0]=0x11; out[1]=0x11; out[2]=0x11; out[3]=0x15; out[4]=0x15; out[5]=0x1B; out[6]=0x11; break;
        case 'X': out[0]=0x11; out[1]=0x11; out[2]=0x0A; out[3]=0x04; out[4]=0x0A; out[5]=0x11; out[6]=0x11; break;
        case 'Y': out[0]=0x11; out[1]=0x11; out[2]=0x0A; out[3]=0x04; out[4]=0x04; out[5]=0x04; out[6]=0x04; break;
        case 'Z': out[0]=0x1F; out[1]=0x01; out[2]=0x02; out[3]=0x04; out[4]=0x08; out[5]=0x10; out[6]=0x1F; break;
        case '0': out[0]=0x0E; out[1]=0x11; out[2]=0x13; out[3]=0x15; out[4]=0x19; out[5]=0x11; out[6]=0x0E; break;
        case '1': out[0]=0x04; out[1]=0x0C; out[2]=0x04; out[3]=0x04; out[4]=0x04; out[5]=0x04; out[6]=0x0E; break;
        case '2': out[0]=0x0E; out[1]=0x11; out[2]=0x01; out[3]=0x02; out[4]=0x04; out[5]=0x08; out[6]=0x1F; break;
        case '3': out[0]=0x1F; out[1]=0x02; out[2]=0x04; out[3]=0x02; out[4]=0x01; out[5]=0x11; out[6]=0x0E; break;
        case '4': out[0]=0x02; out[1]=0x06; out[2]=0x0A; out[3]=0x12; out[4]=0x1F; out[5]=0x02; out[6]=0x02; break;
        case '5': out[0]=0x1F; out[1]=0x10; out[2]=0x1E; out[3]=0x01; out[4]=0x01; out[5]=0x11; out[6]=0x0E; break;
        case '6': out[0]=0x06; out[1]=0x08; out[2]=0x10; out[3]=0x1E; out[4]=0x11; out[5]=0x11; out[6]=0x0E; break;
        case '7': out[0]=0x1F; out[1]=0x01; out[2]=0x02; out[3]=0x04; out[4]=0x08; out[5]=0x08; out[6]=0x08; break;
        case '8': out[0]=0x0E; out[1]=0x11; out[2]=0x11; out[3]=0x0E; out[4]=0x11; out[5]=0x11; out[6]=0x0E; break;
        case '9': out[0]=0x0E; out[1]=0x11; out[2]=0x11; out[3]=0x0F; out[4]=0x01; out[5]=0x02; out[6]=0x0C; break;
        case ':': out[0]=0x00; out[1]=0x04; out[2]=0x04; out[3]=0x00; out[4]=0x04; out[5]=0x04; out[6]=0x00; break;
        case '.': out[0]=0x00; out[1]=0x00; out[2]=0x00; out[3]=0x00; out[4]=0x00; out[5]=0x0C; out[6]=0x0C; break;
        case ',': out[0]=0x00; out[1]=0x00; out[2]=0x00; out[3]=0x00; out[4]=0x04; out[5]=0x04; out[6]=0x08; break;
        case '-': out[0]=0x00; out[1]=0x00; out[2]=0x00; out[3]=0x1F; out[4]=0x00; out[5]=0x00; out[6]=0x00; break;
        case '_': out[0]=0x00; out[1]=0x00; out[2]=0x00; out[3]=0x00; out[4]=0x00; out[5]=0x00; out[6]=0x1F; break;
        case '/': out[0]=0x01; out[1]=0x02; out[2]=0x02; out[3]=0x04; out[4]=0x08; out[5]=0x08; out[6]=0x10; break;
        case '+': out[0]=0x00; out[1]=0x04; out[2]=0x04; out[3]=0x1F; out[4]=0x04; out[5]=0x04; out[6]=0x00; break;
        case '*': out[0]=0x00; out[1]=0x15; out[2]=0x0E; out[3]=0x1F; out[4]=0x0E; out[5]=0x15; out[6]=0x00; break;
        case '=': out[0]=0x00; out[1]=0x00; out[2]=0x1F; out[3]=0x00; out[4]=0x1F; out[5]=0x00; out[6]=0x00; break;
        case '!': out[0]=0x04; out[1]=0x04; out[2]=0x04; out[3]=0x04; out[4]=0x04; out[5]=0x00; out[6]=0x04; break;
        case '(': out[0]=0x02; out[1]=0x04; out[2]=0x08; out[3]=0x08; out[4]=0x08; out[5]=0x04; out[6]=0x02; break;
        case ')': out[0]=0x08; out[1]=0x04; out[2]=0x02; out[3]=0x02; out[4]=0x02; out[5]=0x04; out[6]=0x08; break;
        case '&': out[0]=0x0C; out[1]=0x12; out[2]=0x14; out[3]=0x08; out[4]=0x15; out[5]=0x12; out[6]=0x0D; break;
        default: break;
    }
}

static void drawText(SDL_Renderer* r, const char* text, int x, int y, int scale, uint8_t cr, uint8_t cg, uint8_t cb) {
    if (!text) return;
    SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
    int cx = x;
    for (int i = 0; text[i] != '\0'; ++i) {
        if (text[i] != ' ') {
            uint8_t g[7];
            getGlyph5x7(text[i], g);
            for (int row = 0; row < 7; ++row) {
                for (int col = 0; col < 5; ++col) {
                    if (g[row] & (1 << (4 - col))) {
                        SDL_Rect px = { cx + col * scale, y + row * scale, scale, scale };
                        SDL_RenderFillRect(r, &px);
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

static void drawTextMax(SDL_Renderer* r, const char* text, int x, int y, int scale, int maxChars, uint8_t cr, uint8_t cg, uint8_t cb) {
    char buf[80];
    int n = 0;
    while (text && text[n] != '\0' && n < maxChars && n < 76) {
        buf[n] = text[n];
        ++n;
    }
    if (text && text[n] != '\0' && maxChars > 3) {
        buf[maxChars - 3] = '.';
        buf[maxChars - 2] = '.';
        buf[maxChars - 1] = '.';
        buf[maxChars] = '\0';
    } else {
        buf[n] = '\0';
    }
    drawText(r, buf, x, y, scale, cr, cg, cb);
}

static void fillRect(SDL_Renderer* r, int x, int y, int w, int h, uint8_t cr, uint8_t cg, uint8_t cb) {
    SDL_Rect rc = { x, y, w, h };
    SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
    SDL_RenderFillRect(r, &rc);
}

static void strokeRect(SDL_Renderer* r, int x, int y, int w, int h, int thickness, uint8_t cr, uint8_t cg, uint8_t cb) {
    SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
    for (int i = 0; i < thickness; ++i) {
        SDL_Rect rc = { x + i, y + i, w - 2 * i, h - 2 * i };
        SDL_RenderDrawRect(r, &rc);
    }
}

// ============================================================
// Favorites Storage
// ============================================================
static void rebuildFavList() {
    g_favCount = 0;
    for (int i = 0; i < g_gameCount; ++i) {
        if (g_games[i].favorite) {
            g_favIndices[g_favCount++] = i;
        }
    }
}

static void loadFavorites() {
    FILE* f = fopen(FAV_FILE, "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;
        for (int i = 0; i < g_gameCount; ++i) {
            if (strcmp(g_games[i].titleId, line) == 0) {
                g_games[i].favorite = true;
            }
        }
    }
    fclose(f);
    rebuildFavList();
}

static void saveFavorites() {
    FILE* f = fopen(FAV_FILE, "w");
    if (!f) return;
    for (int i = 0; i < g_gameCount; ++i) {
        if (g_games[i].favorite) {
            fprintf(f, "%s\n", g_games[i].titleId);
        }
    }
    fclose(f);
}

// ============================================================
// Binary PS4 param.sfo Parser
// ============================================================
static uint32_t readU32LE(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t readU16LE(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static bool parseParamSfo(const char* path, GameEntry* entry) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;

    uint8_t buf[8192];
    size_t sz = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    if (sz < 20) return false;
    if (readU32LE(buf) != 0x46535000u) return false;

    uint32_t keyTableStart  = readU32LE(buf + 8);
    uint32_t dataTableStart = readU32LE(buf + 12);
    uint32_t entryCount     = readU32LE(buf + 16);

    if (entryCount > 256 || keyTableStart >= sz || dataTableStart >= sz) return false;

    bool foundTitle = false;
    for (uint32_t i = 0; i < entryCount; ++i) {
        size_t off = 20 + (size_t)i * 16;
        if (off + 16 > sz) break;

        uint16_t keyOff  = readU16LE(buf + off);
        uint16_t dataFmt = readU16LE(buf + off + 2);
        uint32_t dataLen = readU32LE(buf + off + 4);
        uint32_t dataOff = readU32LE(buf + off + 12);

        if (keyTableStart + keyOff >= sz) continue;
        if (dataTableStart + dataOff >= sz) continue;

        const char* key = (const char*)(buf + keyTableStart + keyOff);
        if (dataFmt == 0x0204 || dataFmt == 0x0004) {
            const char* val = (const char*)(buf + dataTableStart + dataOff);
            size_t maxAvail = sz - (dataTableStart + dataOff);
            size_t copyLen = (dataLen < maxAvail) ? dataLen : maxAvail;

            if (strcmp(key, "TITLE") == 0 && copyLen > 0) {
                size_t dst = 0;
                for (size_t k = 0; k < copyLen && val[k] != '\0' && dst < sizeof(entry->title) - 1; ++k) {
                    char ch = val[k];
                    if (ch == '\n' || ch == '\r') ch = ' ';
                    if (ch >= 32 && ch <= 126) entry->title[dst++] = ch;
                }
                entry->title[dst] = '\0';
                foundTitle = (dst > 0);
            } else if (strcmp(key, "TITLE_ID") == 0 && copyLen > 0) {
                size_t dst = 0;
                for (size_t k = 0; k < copyLen && val[k] != '\0' && dst < sizeof(entry->titleId) - 1; ++k) {
                    entry->titleId[dst++] = val[k];
                }
                entry->titleId[dst] = '\0';
            } else if (strcmp(key, "APP_VER") == 0 && copyLen > 0) {
                size_t dst = 0;
                for (size_t k = 0; k < copyLen && val[k] != '\0' && dst < sizeof(entry->version) - 1; ++k) {
                    entry->version[dst++] = val[k];
                }
                entry->version[dst] = '\0';
            } else if (strcmp(key, "CATEGORY") == 0 && copyLen > 0) {
                size_t dst = 0;
                for (size_t k = 0; k < copyLen && val[k] != '\0' && dst < sizeof(entry->category) - 1; ++k) {
                    entry->category[dst++] = val[k];
                }
                entry->category[dst] = '\0';
            }
        }
    }
    return foundTitle;
}

static bool hasTitleId(const char* id) {
    for (int i = 0; i < g_gameCount; ++i) {
        if (strcmp(g_games[i].titleId, id) == 0) return true;
    }
    return false;
}

static void scanDirectory(const char* basePath, bool hasSceSys) {
    DIR* d = opendir(basePath);
    if (!d) return;

    if (strcmp(g_lastScanSource, "NONE") == 0) {
        snprintf(g_lastScanSource, sizeof(g_lastScanSource), "%s", basePath);
    }

    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && g_gameCount < MAX_GAMES) {
        const char* name = ent->d_name;
        if (name[0] == '.') continue;
        if (strlen(name) < 4) continue;

        g_scannedDirs++;
        if (hasTitleId(name)) continue;

        char sfoPath[256];
        if (hasSceSys) {
            snprintf(sfoPath, sizeof(sfoPath), "%s/%s/sce_sys/param.sfo", basePath, name);
        } else {
            snprintf(sfoPath, sizeof(sfoPath), "%s/%s/param.sfo", basePath, name);
        }

        GameEntry e;
        memset(&e, 0, sizeof(e));
        snprintf(e.titleId, sizeof(e.titleId), "%s", name);
        snprintf(e.title, sizeof(e.title), "%s", name);
        snprintf(e.version, sizeof(e.version), "01.00");
        snprintf(e.category, sizeof(e.category), "GD");
        snprintf(e.sourcePath, sizeof(e.sourcePath), "%s", basePath);
        e.favorite = false;

        if (parseParamSfo(sfoPath, &e)) {
            if (!hasTitleId(e.titleId)) {
                g_games[g_gameCount++] = e;
            }
        }
    }
    closedir(d);
}

static void sortGames() {
    for (int i = 0; i < g_gameCount - 1; ++i) {
        for (int j = i + 1; j < g_gameCount; ++j) {
            if (strcmp(g_games[i].title, g_games[j].title) > 0) {
                GameEntry tmp = g_games[i];
                g_games[i] = g_games[j];
                g_games[j] = tmp;
            }
        }
    }
}

static void scanInstalledGames() {
    g_gameCount = 0;
    g_favCount = 0;
    g_scannedDirs = 0;
    snprintf(g_lastScanSource, sizeof(g_lastScanSource), "NONE");

    scanDirectory("/user/appmeta", false);
    scanDirectory("/user/appmeta/external", false);
    scanDirectory("/user/app", true);
    scanDirectory("/mnt/ext0/user/app", true);
    scanDirectory("/mnt/ext0/user/appmeta", false);

    sortGames();
    loadFavorites();
    rebuildFavList();
}

// ============================================================
// Main Application
// ============================================================
int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    // 1. Escape PS4 sandbox so we can read /user/appmeta & /user/app
    g_unjailStatus = tryUnjail();

    // 2. Initialize native PS4 User Service & Pad
    sceUserServiceInitialize(NULL);
    int32_t userId = 0;
    sceUserServiceGetInitialUser(&userId);
    scePadInit();
    int32_t padHandle = scePadOpen(userId, 0, 0, NULL);

    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        return -1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "NEXORA GAME STUDIO",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        SCREEN_W,
        SCREEN_H,
        SDL_WINDOW_SHOWN
    );
    if (!window) {
        SDL_Quit();
        return -1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        renderer = SDL_CreateRenderer(window, -1, 0);
    }
    if (!renderer) {
        SDL_DestroyWindow(window);
        SDL_Quit();
        return -1;
    }

    if (padHandle >= 0) {
        OrbisPadColor col = { 14, 165, 233, 255 };
        scePadSetLightBar(padHandle, &col);
    }

    // 3. Scan real installed games
    scanInstalledGames();

    Screen screen = SCR_HOME;
    int homeCursor = 0;
    int libCursor = 0;
    int libScroll = 0;
    int favCursor = 0;
    int favScroll = 0;

    uint32_t prevButtons = 0;
    uint32_t lastButtons = 0;
    uint32_t lastStickMove = 0;
    bool padConnected = false;
    bool running = true;
    char statusMsg[64];
    snprintf(statusMsg, sizeof(statusMsg), (g_unjailStatus == 0) ? "UNJAIL OK - %d GAMES" : "UNJAIL ERR %d", (g_unjailStatus == 0) ? g_gameCount : g_unjailStatus);
    uint32_t statusTimer = SDL_GetTicks();

    OrbisPadData padData;
    memset(&padData, 0, sizeof(padData));

    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) running = false;
        }

        uint32_t pressed = 0;
        if (padHandle >= 0 && scePadReadState(padHandle, &padData) == 0) {
            padConnected = (padData.connected != 0);
            uint32_t curr = padData.buttons;
            lastButtons = curr;
            pressed = curr & ~prevButtons;
            prevButtons = curr;

            uint32_t nowMs = SDL_GetTicks();
            if (nowMs - lastStickMove > 180) {
                if (padData.leftStick.x < 70)       { pressed |= ORBIS_PAD_BUTTON_LEFT;  lastStickMove = nowMs; }
                else if (padData.leftStick.x > 185) { pressed |= ORBIS_PAD_BUTTON_RIGHT; lastStickMove = nowMs; }
                if (padData.leftStick.y < 70)       { pressed |= ORBIS_PAD_BUTTON_UP;    lastStickMove = nowMs; }
                else if (padData.leftStick.y > 185) { pressed |= ORBIS_PAD_BUTTON_DOWN;  lastStickMove = nowMs; }
            }
        }

        if (pressed & ORBIS_PAD_BUTTON_OPTIONS) {
            running = false;
        }

        if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            scanInstalledGames();
            libCursor = 0; libScroll = 0;
            favCursor = 0; favScroll = 0;
            snprintf(statusMsg, sizeof(statusMsg), "RESCANNED: %d GAMES", g_gameCount);
            statusTimer = SDL_GetTicks();
        }

        if (screen == SCR_HOME) {
            if (pressed & ORBIS_PAD_BUTTON_LEFT)  homeCursor = (homeCursor + 2) % 3;
            if (pressed & ORBIS_PAD_BUTTON_RIGHT) homeCursor = (homeCursor + 1) % 3;
            if (pressed & ORBIS_PAD_BUTTON_CROSS) {
                if (homeCursor == 0) screen = SCR_LIBRARY;
                else if (homeCursor == 1) screen = SCR_FAVORITES;
                else if (homeCursor == 2) screen = SCR_SYSTEM;
            }
        } else if (screen == SCR_LIBRARY) {
            if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
                screen = SCR_HOME;
            } else if (g_gameCount > 0) {
                if (pressed & ORBIS_PAD_BUTTON_UP) {
                    if (libCursor > 0) libCursor--;
                    if (libCursor < libScroll) libScroll = libCursor;
                }
                if (pressed & ORBIS_PAD_BUTTON_DOWN) {
                    if (libCursor < g_gameCount - 1) libCursor++;
                    if (libCursor >= libScroll + VISIBLE_ROWS) libScroll = libCursor - VISIBLE_ROWS + 1;
                }
                if ((pressed & ORBIS_PAD_BUTTON_TRIANGLE) || (pressed & ORBIS_PAD_BUTTON_CROSS)) {
                    g_games[libCursor].favorite = !g_games[libCursor].favorite;
                    rebuildFavList();
                    saveFavorites();
                    snprintf(statusMsg, sizeof(statusMsg), g_games[libCursor].favorite ? "ADDED TO FAVORITES" : "REMOVED FAVORITE");
                    statusTimer = SDL_GetTicks();
                }
            }
        } else if (screen == SCR_FAVORITES) {
            if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
                screen = SCR_HOME;
            } else if (g_favCount > 0) {
                if (pressed & ORBIS_PAD_BUTTON_UP) {
                    if (favCursor > 0) favCursor--;
                    if (favCursor < favScroll) favScroll = favCursor;
                }
                if (pressed & ORBIS_PAD_BUTTON_DOWN) {
                    if (favCursor < g_favCount - 1) favCursor++;
                    if (favCursor >= favScroll + VISIBLE_ROWS) favScroll = favCursor - VISIBLE_ROWS + 1;
                }
                if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
                    int idx = g_favIndices[favCursor];
                    g_games[idx].favorite = false;
                    rebuildFavList();
                    saveFavorites();
                    if (favCursor >= g_favCount && favCursor > 0) favCursor--;
                    snprintf(statusMsg, sizeof(statusMsg), "REMOVED FAVORITE");
                    statusTimer = SDL_GetTicks();
                }
            }
        } else if (screen == SCR_SYSTEM) {
            if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
                screen = SCR_HOME;
            }
        }

        if (SDL_GetTicks() - statusTimer > 4000) {
            snprintf(statusMsg, sizeof(statusMsg), "READY");
        }

        // ============================================================
        // Render Frame
        // ============================================================
        fillRect(renderer, 0, 0, SCREEN_W, SCREEN_H, 10, 15, 28);
        fillRect(renderer, 0, 0, SCREEN_W, 6, 56, 189, 248);

        drawText(renderer, "NEXORA GAME STUDIO", 80, 48, 5, 56, 189, 248);
        drawText(renderer, "YOUR CONSOLE COMPANION", 80, 96, 2, 148, 163, 184);

        char countBadge[48];
        snprintf(countBadge, sizeof(countBadge), "GAMES: %d   FAV: %d", g_gameCount, g_favCount);
        drawText(renderer, countBadge, 1420, 62, 3, 226, 232, 240);

        fillRect(renderer, 80, 134, 1760, 2, 30, 41, 59);

        if (screen == SCR_HOME) {
            drawText(renderer, "WELCOME BACK", 80, 180, 3, 148, 163, 184);
            drawText(renderer, "YOUR GAMES, YOUR SPACE", 80, 218, 6, 248, 250, 252);
            drawText(renderer, (g_unjailStatus == 0) ? "SANDBOX: UNJAILED (FULL ACCESS)" : "SANDBOX: RESTRICTED", 80, 280, 2, (g_unjailStatus == 0) ? 52 : 248, (g_unjailStatus == 0) ? 211 : 113, (g_unjailStatus == 0) ? 153 : 113);

            const char* cardIdx[3]   = { "01  LIBRARY", "02  FAVORITES", "03  SYSTEM" };
            const char* cardTitle[3] = { "GAME LIBRARY", "FAVORITES", "SYSTEM INFO" };
            char cardSub[3][48];
            snprintf(cardSub[0], sizeof(cardSub[0]), "%d INSTALLED TITLES FOUND", g_gameCount);
            snprintf(cardSub[1], sizeof(cardSub[1]), "%d STARRED FAVORITE GAMES", g_favCount);
            snprintf(cardSub[2], sizeof(cardSub[2]), "PAD & UNJAIL DIAGNOSTICS");

            for (int i = 0; i < 3; ++i) {
                int cx = 80 + i * 600;
                int cy = 350;
                int cw = 560;
                int ch = 310;
                bool active = (homeCursor == i);

                fillRect(renderer, cx, cy, cw, ch, active ? 30 : 19, active ? 41 : 28, active ? 59 : 46);
                if (active) {
                    fillRect(renderer, cx, cy, cw, 6, 56, 189, 248);
                    strokeRect(renderer, cx, cy, cw, ch, 3, 56, 189, 248);
                } else {
                    strokeRect(renderer, cx, cy, cw, ch, 2, 45, 58, 82);
                }

                drawText(renderer, cardIdx[i], cx + 36, cy + 40, 2, 56, 189, 248);
                drawText(renderer, cardTitle[i], cx + 36, cy + 115, 4, 248, 250, 252);
                drawText(renderer, cardSub[i], cx + 36, cy + 195, 2, 148, 163, 184);
            }

            fillRect(renderer, 80, 720, 1760, 185, 19, 28, 46);
            strokeRect(renderer, 80, 720, 1760, 185, 2, 45, 58, 82);

            drawText(renderer, "QUICK STATUS", 116, 748, 3, 56, 189, 248);
            drawText(renderer, "APPLICATION", 116, 805, 2, 148, 163, 184);
            drawText(renderer, "NEXORA GAME STUDIO", 116, 838, 3, 248, 250, 252);

            drawText(renderer, "SCAN SOURCE", 760, 805, 2, 148, 163, 184);
            drawTextMax(renderer, g_lastScanSource, 760, 838, 3, 22, 52, 211, 153);

            drawText(renderer, "CONTROLLER", 1360, 805, 2, 148, 163, 184);
            drawText(renderer, padConnected ? "DUALSHOCK 4 CONNECTED" : "NATIVE PAD ACTIVE", 1360, 838, 3, 248, 250, 252);
        }
        else if (screen == SCR_LIBRARY || screen == SCR_FAVORITES) {
            bool isFavView = (screen == SCR_FAVORITES);
            int total = isFavView ? g_favCount : g_gameCount;
            int cursor = isFavView ? favCursor : libCursor;
            int scroll = isFavView ? favScroll : libScroll;

            drawText(renderer, isFavView ? "FAVORITE GAMES" : "GAME LIBRARY", 80, 168, 4, 248, 250, 252);

            char infoLine[80];
            snprintf(infoLine, sizeof(infoLine), "SHOWING %d TITLES  SOURCE: %s", total, g_lastScanSource);
            drawText(renderer, infoLine, 80, 214, 2, 148, 163, 184);

            fillRect(renderer, 80, 252, 1080, 668, 19, 28, 46);
            strokeRect(renderer, 80, 252, 1080, 668, 2, 45, 58, 82);

            if (total == 0) {
                drawText(renderer, isFavView ? "NO FAVORITE GAMES YET" : "NO READABLE GAMES FOUND", 140, 480, 3, 248, 113, 113);
                drawText(renderer, isFavView ? "PRESS TRIANGLE OR X IN LIBRARY TO STAR A GAME" : "CHECK UNJAIL STATUS IN SYSTEM INFO", 140, 535, 2, 148, 163, 184);
                drawText(renderer, "PRESS SQUARE TO RESCAN STORAGE", 140, 580, 2, 56, 189, 248);
            } else {
                for (int row = 0; row < VISIBLE_ROWS; ++row) {
                    int listIdx = scroll + row;
                    if (listIdx >= total) break;
                    int gi = isFavView ? g_favIndices[listIdx] : listIdx;
                    GameEntry* g = &g_games[gi];

                    int ry = 270 + row * 70;
                    bool sel = (listIdx == cursor);
                    if (sel) {
                        fillRect(renderer, 96, ry, 1048, 60, 30, 58, 95);
                        fillRect(renderer, 96, ry, 6, 60, 56, 189, 248);
                    }
                    if (g->favorite) {
                        drawText(renderer, "*", 116, ry + 20, 3, 251, 191, 36);
                    }
                    drawTextMax(renderer, g->title, 152, ry + 18, 3, 30, sel ? 255 : 226, sel ? 255 : 232, sel ? 255 : 240);
                    drawText(renderer, g->titleId, 860, ry + 20, 2, 56, 189, 248);
                    drawText(renderer, g->version, 1020, ry + 20, 2, 148, 163, 184);
                }
            }

            fillRect(renderer, 1200, 252, 640, 668, 19, 28, 46);
            strokeRect(renderer, 1200, 252, 640, 668, 2, 45, 58, 82);
            drawText(renderer, "GAME DETAILS", 1240, 290, 3, 56, 189, 248);

            if (total > 0) {
                int gi = isFavView ? g_favIndices[cursor] : cursor;
                GameEntry* g = &g_games[gi];

                fillRect(renderer, 1240, 340, 560, 2, 45, 58, 82);
                drawText(renderer, "TITLE", 1240, 370, 2, 148, 163, 184);
                drawTextMax(renderer, g->title, 1240, 404, 3, 26, 248, 250, 252);

                drawText(renderer, "TITLE ID", 1240, 480, 2, 148, 163, 184);
                drawText(renderer, g->titleId, 1240, 514, 4, 56, 189, 248);

                drawText(renderer, "VERSION", 1240, 590, 2, 148, 163, 184);
                drawText(renderer, g->version, 1240, 624, 3, 52, 211, 153);

                drawText(renderer, "SOURCE", 1240, 695, 2, 148, 163, 184);
                drawTextMax(renderer, g->sourcePath, 1240, 728, 2, 34, 226, 232, 240);

                drawText(renderer, "FAVORITE", 1240, 795, 2, 148, 163, 184);
                drawText(renderer, g->favorite ? "YES (STARRED)" : "NO", 1240, 828, 3, g->favorite ? 251 : 148, g->favorite ? 191 : 163, g->favorite ? 36 : 184);
            } else {
                drawText(renderer, "NO SELECTION", 1240, 380, 3, 100, 116, 139);
            }
        }
        else if (screen == SCR_SYSTEM) {
            drawText(renderer, "SYSTEM & CONTROLLER DIAGNOSTICS", 80, 168, 4, 248, 250, 252);

            fillRect(renderer, 80, 252, 860, 640, 19, 28, 46);
            strokeRect(renderer, 80, 252, 860, 640, 2, 45, 58, 82);
            drawText(renderer, "LIBRARY SCANNER", 120, 290, 3, 56, 189, 248);

            char buf[80];
            snprintf(buf, sizeof(buf), "UNJAIL STATUS: %d (%s)", g_unjailStatus, (g_unjailStatus == 0) ? "OK" : "ERR");
            drawText(renderer, buf, 120, 360, 3, (g_unjailStatus == 0) ? 52 : 248, (g_unjailStatus == 0) ? 211 : 113, (g_unjailStatus == 0) ? 153 : 113);
            snprintf(buf, sizeof(buf), "GAMES FOUND: %d", g_gameCount);
            drawText(renderer, buf, 120, 420, 3, 52, 211, 153);
            snprintf(buf, sizeof(buf), "DIRECTORIES SCANNED: %d", g_scannedDirs);
            drawText(renderer, buf, 120, 480, 3, 226, 232, 240);
            snprintf(buf, sizeof(buf), "PRIMARY PATH: %s", g_lastScanSource);
            drawTextMax(renderer, buf, 120, 540, 2, 42, 226, 232, 240);
            snprintf(buf, sizeof(buf), "FAVORITES FILE: %s", FAV_FILE);
            drawText(renderer, buf, 120, 595, 2, 148, 163, 184);

            fillRect(renderer, 980, 252, 860, 640, 19, 28, 46);
            strokeRect(renderer, 980, 252, 860, 640, 2, 45, 58, 82);
            drawText(renderer, "DUALSHOCK 4 LIVE STATE", 1020, 290, 3, 56, 189, 248);

            snprintf(buf, sizeof(buf), "PAD HANDLE: %d  USER: %d", padHandle, userId);
            drawText(renderer, buf, 1020, 360, 3, 226, 232, 240);
            snprintf(buf, sizeof(buf), "CONNECTED: %s", padConnected ? "YES" : "POLLING");
            drawText(renderer, buf, 1020, 420, 3, padConnected ? 52 : 251, padConnected ? 211 : 191, padConnected ? 153 : 36);
            snprintf(buf, sizeof(buf), "BUTTONS MASK: 0X%08X", lastButtons);
            drawText(renderer, buf, 1020, 480, 3, 56, 189, 248);
            snprintf(buf, sizeof(buf), "L-STICK: X=%d  Y=%d", (int)padData.leftStick.x, (int)padData.leftStick.y);
            drawText(renderer, buf, 1020, 540, 3, 226, 232, 240);
            snprintf(buf, sizeof(buf), "R-STICK: X=%d  Y=%d", (int)padData.rightStick.x, (int)padData.rightStick.y);
            drawText(renderer, buf, 1020, 600, 3, 226, 232, 240);
            snprintf(buf, sizeof(buf), "TRIGGERS: L2=%d  R2=%d", (int)padData.analogButtons.l2, (int)padData.analogButtons.r2);
            drawText(renderer, buf, 1020, 660, 3, 226, 232, 240);
        }

        fillRect(renderer, 0, 995, SCREEN_W, 85, 13, 19, 34);
        fillRect(renderer, 0, 995, SCREEN_W, 2, 30, 41, 59);
        drawText(renderer, statusMsg, 80, 1028, 2, 52, 211, 153);
        drawText(renderer, "X SELECT   O BACK   TRIANGLE FAV   SQUARE RESCAN   OPTIONS EXIT", 790, 1028, 2, 226, 232, 240);

        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    if (padHandle >= 0) scePadClose(padHandle);
    sceUserServiceTerminate();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
 
