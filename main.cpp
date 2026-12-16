#include <SDL2/SDL.h>
#include <vector>
#include <cstdlib>
#include <ctime>
#include <cstdint>

struct Point {
    int x;
    int y;
};

enum Direction { DIR_UP, DIR_DOWN, DIR_LEFT, DIR_RIGHT };

static const int CELL_SIZE = 40;
static const int GRID_W = 40; // 1600 px
static const int GRID_H = 22; // 880 px
static const int OFFSET_X = (1920 - GRID_W * CELL_SIZE) / 2;
static const int OFFSET_Y = 140;

// 3x5 bitmap font for digits 0-9
static const uint8_t DIGITS[10][5] = {
    {0b111, 0b101, 0b101, 0b101, 0b111}, // 0
    {0b010, 0b110, 0b010, 0b010, 0b111}, // 1
    {0b111, 0b001, 0b111, 0b100, 0b111}, // 2
    {0b111, 0b001, 0b111, 0b001, 0b111}, // 3
    {0b101, 0b101, 0b111, 0b001, 0b001}, // 4
    {0b111, 0b100, 0b111, 0b001, 0b111}, // 5
    {0b111, 0b100, 0b111, 0b101, 0b111}, // 6
    {0b111, 0b001, 0b001, 0b010, 0b010}, // 7
    {0b111, 0b101, 0b111, 0b101, 0b111}, // 8
    {0b111, 0b101, 0b111, 0b001, 0b111}  // 9
};

static void drawDigit(SDL_Renderer* r, int d, int x, int y, int scale) {
    if (d < 0 || d > 9) return;
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 3; ++col) {
            if (DIGITS[d][row] & (1 << (2 - col))) {
                SDL_Rect px = { x + col * scale, y + row * scale, scale - 1, scale - 1 };
                SDL_RenderFillRect(r, &px);
            }
        }
    }
}

static void drawNumber(SDL_Renderer* r, int num, int x, int y, int scale) {
    if (num == 0) {
        drawDigit(r, 0, x, y, scale);
        return;
    }
    int digits[10];
    int count = 0;
    while (num > 0 && count < 10) {
        digits[count++] = num % 10;
        num /= 10;
    }
    for (int i = count - 1; i >= 0; --i) {
        drawDigit(r, digits[i], x + (count - 1 - i) * (scale * 4), y, scale);
    }
}

static Point spawnFood(const std::vector<Point>& snake) {
    while (true) {
        Point p = { std::rand() % GRID_W, std::rand() % GRID_H };
        bool onSnake = false;
        for (const auto& s : snake) {
            if (s.x == p.x && s.y == p.y) {
                onSnake = true;
                break;
            }
        }
        if (!onSnake) return p;
    }
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    std::srand(static_cast<unsigned>(std::time(nullptr)));

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) < 0) {
        return -1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "PS4 Neon Snake",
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

    SDL_Joystick* joystick = nullptr;
    if (SDL_NumJoysticks() > 0) {
        joystick = SDL_JoystickOpen(0);
    }

    std::vector<Point> snake;
    Direction dir = DIR_RIGHT;
    Direction nextDir = DIR_RIGHT;
    Point food = { 20, 11 };
    int score = 0;
    int bestScore = 0;
    bool gameOver = false;
    bool running = true;

    auto resetGame = [&]() {
        snake.clear();
        snake.push_back({ 10, 11 });
        snake.push_back({ 9, 11 });
        snake.push_back({ 8, 11 });
        dir = DIR_RIGHT;
        nextDir = DIR_RIGHT;
        food = spawnFood(snake);
        score = 0;
        gameOver = false;
    };
    resetGame();

    uint32_t lastTick = SDL_GetTicks();
    SDL_Event event;

    while (running) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_JOYDEVICEADDED && !joystick) {
                joystick = SDL_JoystickOpen(event.jdevice.which);
            } else if (event.type == SDL_JOYHATMOTION) {
                uint8_t hat = event.jhat.value;
                if ((hat & SDL_HAT_UP) && dir != DIR_DOWN) nextDir = DIR_UP;
                else if ((hat & SDL_HAT_DOWN) && dir != DIR_UP) nextDir = DIR_DOWN;
                else if ((hat & SDL_HAT_LEFT) && dir != DIR_RIGHT) nextDir = DIR_LEFT;
                else if ((hat & SDL_HAT_RIGHT) && dir != DIR_LEFT) nextDir = DIR_RIGHT;
            } else if (event.type == SDL_JOYAXISMOTION) {
                const int DEADZONE = 14000;
                if (event.jaxis.axis == 0) {
                    if (event.jaxis.value < -DEADZONE && dir != DIR_RIGHT) nextDir = DIR_LEFT;
                    else if (event.jaxis.value > DEADZONE && dir != DIR_LEFT) nextDir = DIR_RIGHT;
                } else if (event.jaxis.axis == 1) {
                    if (event.jaxis.value < -DEADZONE && dir != DIR_DOWN) nextDir = DIR_UP;
                    else if (event.jaxis.value > DEADZONE && dir != DIR_UP) nextDir = DIR_DOWN;
                }
            } else if (event.type == SDL_JOYBUTTONDOWN) {
                if (event.jbutton.button == 9 || event.jbutton.button == 7) {
                    running = false; // Options exits
                } else if (gameOver) {
                    resetGame(); // Any face button restarts
                }
            }
        }

        uint32_t now = SDL_GetTicks();
        uint32_t stepMs = (score * 2 < 50) ? (115 - score * 2) : 65;

        if (!gameOver && (now - lastTick >= stepMs)) {
            lastTick = now;
            dir = nextDir;

            Point head = snake[0];
            if (dir == DIR_UP) head.y -= 1;
            else if (dir == DIR_DOWN) head.y += 1;
            else if (dir == DIR_LEFT) head.x -= 1;
            else if (dir == DIR_RIGHT) head.x += 1;

            // Check wall collision
            if (head.x < 0 || head.x >= GRID_W || head.y < 0 || head.y >= GRID_H) {
                gameOver = true;
            } else {
                // Check self collision
                for (const auto& s : snake) {
                    if (s.x == head.x && s.y == head.y) {
                        gameOver = true;
                        break;
                    }
                }
            }

            if (!gameOver) {
                snake.insert(snake.begin(), head);
                if (head.x == food.x && head.y == food.y) {
                    score += 1;
                    if (score > bestScore) bestScore = score;
                    food = spawnFood(snake);
                } else {
                    snake.pop_back();
                }
            }
        }

        // Background
        SDL_SetRenderDrawColor(renderer, 10, 15, 28, 255);
        SDL_RenderClear(renderer);

        // Top HUD bar
        SDL_Rect hudBar = { OFFSET_X, 30, GRID_W * CELL_SIZE, 80 };
        SDL_SetRenderDrawColor(renderer, 20, 30, 50, 255);
        SDL_RenderFillRect(renderer, &hudBar);

        // Score (left, emerald) & Best Score (right, amber)
        SDL_SetRenderDrawColor(renderer, 52, 211, 153, 255);
        drawNumber(renderer, score, OFFSET_X + 30, 45, 10);

        SDL_SetRenderDrawColor(renderer, 251, 191, 36, 255);
        drawNumber(renderer, bestScore, OFFSET_X + GRID_W * CELL_SIZE - 180, 45, 10);

        // Arena background & subtle grid
        SDL_Rect arena = { OFFSET_X, OFFSET_Y, GRID_W * CELL_SIZE, GRID_H * CELL_SIZE };
        SDL_SetRenderDrawColor(renderer, 15, 23, 42, 255);
        SDL_RenderFillRect(renderer, &arena);

        SDL_SetRenderDrawColor(renderer, 24, 35, 58, 255);
        for (int gx = 1; gx < GRID_W; ++gx) {
            SDL_RenderDrawLine(renderer, OFFSET_X + gx * CELL_SIZE, OFFSET_Y,
                               OFFSET_X + gx * CELL_SIZE, OFFSET_Y + GRID_H * CELL_SIZE);
        }
        for (int gy = 1; gy < GRID_H; ++gy) {
            SDL_RenderDrawLine(renderer, OFFSET_X, OFFSET_Y + gy * CELL_SIZE,
                               OFFSET_X + GRID_W * CELL_SIZE, OFFSET_Y + gy * CELL_SIZE);
        }

        // Arena border
        if (gameOver) {
            SDL_SetRenderDrawColor(renderer, 244, 63, 94, 255);
        } else {
            SDL_SetRenderDrawColor(renderer, 56, 189, 248, 255);
        }
        SDL_RenderDrawRect(renderer, &arena);

        // Food
        SDL_Rect foodRect = {
            OFFSET_X + food.x * CELL_SIZE + 5,
            OFFSET_Y + food.y * CELL_SIZE + 5,
            CELL_SIZE - 10,
            CELL_SIZE - 10
        };
        SDL_SetRenderDrawColor(renderer, 244, 63, 94, 255);
        SDL_RenderFillRect(renderer, &foodRect);

        // Snake
        for (size_t i = 0; i < snake.size(); ++i) {
            SDL_Rect seg = {
                OFFSET_X + snake[i].x * CELL_SIZE + 3,
                OFFSET_Y + snake[i].y * CELL_SIZE + 3,
                CELL_SIZE - 6,
                CELL_SIZE - 6
            };
            if (i == 0) {
                SDL_SetRenderDrawColor(renderer, 56, 189, 248, 255); // Head
            } else {
                SDL_SetRenderDrawColor(renderer, 16, 185, 129, 255); // Body
            }
            SDL_RenderFillRect(renderer, &seg);
        }

        // Game Over banner
        if (gameOver) {
            SDL_Rect overBox = { 660, 440, 600, 220 };
            SDL_SetRenderDrawColor(renderer, 30, 15, 25, 240);
            SDL_RenderFillRect(renderer, &overBox);
            SDL_SetRenderDrawColor(renderer, 244, 63, 94, 255);
            SDL_RenderDrawRect(renderer, &overBox);

            // Show final score centered in the Game Over box
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            drawNumber(renderer, score, 910, 505, 18);
        }

        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    if (joystick) SDL_JoystickClose(joystick);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
