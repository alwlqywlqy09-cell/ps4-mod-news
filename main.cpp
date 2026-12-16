#include <time.h>
#include <SDL2/SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

static const int W = 1920, H = 1080;

static SDL_Color BG = {8, 12, 24, 255};
static SDL_Color PANEL = {17, 25, 43, 255};
static SDL_Color PANEL2 = {23, 34, 57, 255};

static SDL_Color CYAN = {48, 214, 235, 255};
static SDL_Color WHITE = {235, 243, 255, 255};
static SDL_Color MUTED = {130, 151, 178, 255};
static SDL_Color GREEN = {80, 220, 160, 255};
static SDL_Color ORANGE = {255, 181, 85, 255};

static int page = 0;
static int selected = 0;
static int theme = 0;

static bool running = true;
static bool showHelp = true;

static SDL_Window* win = nullptr;
static SDL_Renderer* ren = nullptr;

static const unsigned char font[36][7] = {
    {14,17,19,21,25,17,14},
    {4,12,4,4,4,4,14},
    {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2},
    {31,16,16,30,1,1,30},
    {6,8,16,30,17,17,14},
    {31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14},
    {14,17,17,15,1,2,12},

    {14,17,17,31,17,17,17},
    {30,17,17,30,17,17,30},
    {14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31},
    {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15},
    {17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14},
    {7,2,2,2,2,18,12},

    {17,18,20,24,20,18,17},
    {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},
    {17,25,21,19,17,17,17},
    {14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13},
    {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},
    {31,4,4,4,4,4,4},

    {17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10},
    {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},
    {31,1,2,4,8,16,31}
};

static int glyph(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';

    if (c >= 'A' && c <= 'Z')
        return 10 + c - 'A';

    if (c >= 'a' && c <= 'z')
        return 10 + c - 'a';

    return -1;
}

static void color(SDL_Color c) {
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
}

static void rect(int x, int y, int w, int h,
                 SDL_Color c, int radius = 0) {
    (void)radius;
    color(c);
    SDL_Rect r{x, y, w, h};
    SDL_RenderFillRect(ren, &r);
}

static void outline(int x, int y, int w, int h, SDL_Color c) {
    color(c);
    SDL_Rect r{x, y, w, h};
    SDL_RenderDrawRect(ren, &r);
}

static void text(const std::string& s, int x, int y,
                 int scale, SDL_Color c) {
    color(c);

    for (char ch : s) {
        if (ch == ' ') {
            x += 4 * scale;
            continue;
        }

        int g = glyph(ch);

        if (g >= 0) {
            for (int row = 0; row < 7; row++) {
                for (int col = 0; col < 5; col++) {
                    if (font[g][row] & (1 << (4 - col))) {
                        SDL_Rect p{
                            x + col * scale,
                            y + row * scale,
                            scale,
                            scale
                        };

                        SDL_RenderFillRect(ren, &p);
                    }
                }
            }
        }

        x += 6 * scale;
    }
}

static void panel(int x, int y, int w, int h) {
    rect(x, y, w, h, PANEL);
    outline(x, y, w, h, {39, 57, 83, 255});
}

static void header(const char* subtitle) {
    rect(0, 0, W, H, BG);
    rect(0, 0, W, 8, CYAN);

    text("NEXORA", 72, 48, 7, WHITE);
    text("GAME STUDIO", 350, 62, 3, CYAN);
    text(subtitle, 72, 132, 3, MUTED);

    rect(72, 174, 1776, 2, {39, 57, 83, 255});
    rect(72, 1000, 1776, 2, {39, 57, 83, 255});

    text("NEXORA HOMEBREW / PS4", 72, 1020, 2, MUTED);
    text("X SELECT     O BACK     OPTIONS EXIT",
         1320, 1020, 2, MUTED);
}

static void card(int x, int y, int w, int h,
                 const char* tag,
                 const char* title,
                 const char* desc,
                 bool active) {

    panel(x, y, w, h);

    if (active)
        rect(x, y, 7, h, CYAN);

    text(tag, x + 28, y + 25, 2, CYAN);
    text(title, x + 28, y + 68, 4, WHITE);
    text(desc, x + 28, y + 120, 2, MUTED);
}

static void dashboard() {
    header("YOUR CONSOLE COMPANION");

    text("WELCOME BACK", 78, 220, 3, MUTED);
    text("YOUR GAMES. YOUR SPACE.", 78, 270, 6, WHITE);

    text("A clean home for your PS4 library and tools.",
         80, 330, 2, MUTED);

    card(78, 420, 535, 210,
         "01 / LIBRARY",
         "GAME LIBRARY",
         "Browse and organize your collection",
         selected == 0);

    card(640, 420, 535, 210,
         "02 / FAVORITES",
         "FAVORITES",
         "Keep your preferred titles close",
         selected == 1);

    card(1202, 420, 640, 210,
         "03 / SYSTEM",
         "SYSTEM INFO",
         "View app and runtime information",
         selected == 2);

    panel(78, 680, 1764, 220);

    text("QUICK STATUS", 110, 710, 3, CYAN);

    text("APPLICATION", 110, 770, 2, MUTED);
    text("NEXORA GAME STUDIO", 110, 810, 3, WHITE);

    text("MODE", 690, 770, 2, MUTED);
    text("OFFLINE FIRST", 690, 810, 3, GREEN);

    text("CONTROLLER", 1180, 770, 2, MUTED);
    text("DUALSHOCK 4 / SDL INPUT", 1180, 810, 3, WHITE);
}

static const char* games[] = {
    "GAME LIBRARY DEMO",
    "ADD YOUR OWN TITLES",
    "LOCAL COLLECTION",
    "FAVORITE GAMES"
};

static void library() {
    header("LIBRARY / LOCAL CATALOG");

    text("YOUR COLLECTION", 80, 220, 4, WHITE);

    text("This starter build does not scan protected PS4 system databases.",
         80, 270, 2, MUTED);

    for (int i = 0; i < 4; i++) {
        int y = 340 + i * 135;

        panel(80, y, 1760, 105);

        rect(100, y + 18, 70, 70,
             i == selected ? CYAN : PANEL2);

        text(i == selected ? ">" : " ",
             125, y + 43, 3, BG);

        text(games[i], 210, y + 28, 3,
             i == selected ? CYAN : WHITE);

        text(
            i == 0
                ? "Sample entry / no game files changed"
                : "Catalog feature placeholder",
            210, y + 68, 2, MUTED
        );
    }
}

static void favorites() {
    header("FAVORITES / PERSONAL SHORTLIST");

    text("YOUR FAVORITES", 80, 230, 4, WHITE);

    panel(80, 320, 1760, 360);

    text("NO FAVORITES YET", 130, 390, 4, CYAN);

    text("The first version provides the interface and navigation.",
         130, 465, 2, MUTED);

    text("A future update can add a user-managed local catalog.",
         130, 510, 2, MUTED);
}

static void systemInfo() {
    header("SYSTEM / APPLICATION INFORMATION");

    panel(80, 230, 1760, 570);

    text("NEXORA GAME STUDIO", 130, 290, 5, WHITE);

    text("VERSION", 130, 410, 2, MUTED);
    text("0.1.0 / FOUNDATION BUILD", 130, 450, 3, CYAN);

    text("RENDERER", 130, 530, 2, MUTED);

    SDL_RendererInfo info{};
    SDL_GetRendererInfo(ren, &info);

    text(info.name ? info.name : "SDL RENDERER",
         130, 570, 3, WHITE);

    text("DISPLAY", 1000, 410, 2, MUTED);
    text("1920 X 1080 TARGET", 1000, 450, 3, WHITE);

    text("NETWORK", 1000, 530, 2, MUTED);
    text("NOT REQUIRED", 1000, 570, 3, GREEN);
}

static void settings() {
    header("SETTINGS / DISPLAY");

    text("APPEARANCE", 90, 250, 4, WHITE);

    panel(80, 330, 1760, 130);

    text("ACCENT COLOR", 125, 375, 3, MUTED);
    text(theme ? "VIOLET" : "NEXORA CYAN",
         800, 375, 3, CYAN);

    text("PRESS X TO CHANGE THE ACCENT",
         125, 420, 2, MUTED);

    panel(80, 500, 1760, 130);

    text("NAVIGATION", 125, 545, 3, MUTED);
    text("DPAD / LEFT STICK / X / O / OPTIONS",
         800, 545, 2, WHITE);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    if (SDL_Init(
        SDL_INIT_VIDEO |
        SDL_INIT_GAMECONTROLLER |
        SDL_INIT_JOYSTICK
    ) != 0) {
        return 1;
    }

    win = SDL_CreateWindow(
        "NEXORA GAME STUDIO",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        W,
        H,
        SDL_WINDOW_SHOWN
    );

    if (!win) {
        SDL_Quit();
        return 2;
    }

    ren = SDL_CreateRenderer(
        win, -1, SDL_RENDERER_ACCELERATED
    );

    if (!ren) {
        ren = SDL_CreateRenderer(
            win, -1, SDL_RENDERER_SOFTWARE
        );
    }

    if (!ren) {
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 3;
    }

    SDL_GameController* pad = nullptr;

    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            pad = SDL_GameControllerOpen(i);
            break;
        }
    }

    while (running) {
        SDL_Event e;

        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT)
                running = false;

            if (e.type == SDL_KEYDOWN) {
                if (e.key.keysym.sym == SDLK_ESCAPE)
                    running = false;

                if (e.key.keysym.sym == SDLK_RIGHT ||
                    e.key.keysym.sym == SDLK_DOWN) {
                    selected = (selected + 1) % 3;
                }

                if (e.key.keysym.sym == SDLK_LEFT ||
                    e.key.keysym.sym == SDLK_UP) {
                    selected = (selected + 2) % 3;
                }

                if (e.key.keysym.sym == SDLK_RETURN) {
                    if (page == 0)
                        page = selected + 1;
                    else if (page == 4)
                        theme = !theme;
                }

                if (e.key.keysym.sym == SDLK_BACKSPACE)
                    page = 0;
            }

            if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                auto b = e.cbutton.button;

                if (b == SDL_CONTROLLER_BUTTON_START) {
                    running = false;
                }
                else if (
                    b == SDL_CONTROLLER_BUTTON_B ||
                    b == SDL_CONTROLLER_BUTTON_BACK
                ) {
                    page = 0;
                }
                else if (
                    b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ||
                    b == SDL_CONTROLLER_BUTTON_DPAD_DOWN
                ) {
                    selected = (selected + 1) % 4;
                }
                else if (
                    b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ||
                    b == SDL_CONTROLLER_BUTTON_DPAD_UP
                ) {
                    selected = (selected + 3) % 4;
                }
                else if (b == SDL_CONTROLLER_BUTTON_A) {
                    if (page == 0)
                        page = selected + 1;
                    else if (page == 4)
                        theme = !theme;
                }
            }
        }

        color(BG);
        SDL_RenderClear(ren);

        if (page == 0)
            dashboard();
        else if (page == 1)
            library();
        else if (page == 2)
            favorites();
        else if (page == 3)
            systemInfo();
        else
            settings();

        if (theme) {
            color({175, 110, 255, 255});
            SDL_Rect r{0, 0, W, 8};
            SDL_RenderFillRect(ren, &r);
        }

        SDL_RenderPresent(ren);
        SDL_Delay(16);
    }

    if (pad)
        SDL_GameControllerClose(pad);

    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();

    return 0;
}
