#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stdint.h>

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) < 0) {
        if (SDL_Init(SDL_INIT_VIDEO) < 0) {
            return -1;
        }
    }

    SDL_Window* window = SDL_CreateWindow(
        "My PS4 Homebrew",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        1920,
        1080,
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

    SDL_GameController* controller = nullptr;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            controller = SDL_GameControllerOpen(i);
            if (controller) break;
        }
    }

    uint8_t bgR = 15, bgG = 23, bgB = 42;
    bool running = true;
    SDL_Event event;

    while (running) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_CONTROLLERDEVICEADDED && !controller) {
                controller = SDL_GameControllerOpen(event.cdevice.which);
            } else if (event.type == SDL_CONTROLLERBUTTONDOWN) {
                switch (event.cbutton.button) {
                    case SDL_CONTROLLER_BUTTON_A: // Cross (X) -> Blue
                        bgR = 30; bgG = 64; bgB = 175;
                        break;
                    case SDL_CONTROLLER_BUTTON_B: // Circle (O) -> Red
                        bgR = 153; bgG = 27; bgB = 27;
                        break;
                    case SDL_CONTROLLER_BUTTON_X: // Square -> Purple
                        bgR = 107; bgG = 33; bgB = 168;
                        break;
                    case SDL_CONTROLLER_BUTTON_Y: // Triangle -> Green
                        bgR = 22; bgG = 101; bgB = 52;
                        break;
                    case SDL_CONTROLLER_BUTTON_START: // Options -> Exit
                        running = false;
                        break;
                    default:
                        break;
                }
            }
        }

        SDL_SetRenderDrawColor(renderer, bgR, bgG, bgB, 255);
        SDL_RenderClear(renderer);

        SDL_Rect card = { 460, 290, 1000, 500 };
        SDL_SetRenderDrawColor(renderer, 30, 41, 59, 255);
        SDL_RenderFillRect(renderer, &card);

        SDL_SetRenderDrawColor(renderer, 56, 189, 248, 255);
        SDL_RenderDrawRect(renderer, &card);

        SDL_Rect bar1 = { 560, 480, 160, 120 };
        SDL_Rect bar2 = { 770, 480, 160, 120 };
        SDL_Rect bar3 = { 980, 480, 160, 120 };
        SDL_Rect bar4 = { 1190, 480, 160, 120 };

        SDL_SetRenderDrawColor(renderer, 96, 165, 250, 255);
        SDL_RenderFillRect(renderer, &bar1);
        SDL_SetRenderDrawColor(renderer, 248, 113, 113, 255);
        SDL_RenderFillRect(renderer, &bar2);
        SDL_SetRenderDrawColor(renderer, 244, 114, 182, 255);
        SDL_RenderFillRect(renderer, &bar3);
        SDL_SetRenderDrawColor(renderer, 74, 222, 128, 255);
        SDL_RenderFillRect(renderer, &bar4);

        SDL_RenderPresent(renderer);
    }

    if (controller) SDL_GameControllerClose(controller);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

