// Initial D car state: a drift penalty display (ID_PENALTY_HUD) and a research recorder (LINDBERGH_CARLOG).
//
// The penalty (found in ID4 export Rev B, cMoriCar::execMoriCar): every frame the game sets
//   car+0x40 = slip angle (heading against direction of travel, radians, capped at 0.6)
//   car+0x44 = 1 - clamp(20 * min(1, slip - 0.30 * slipTable[c]) * min(1, speed - 0.48 * speedTable[c]), 0, 1)
// where c is the car's category (car+0x10a8) and speed is the physics object's normalised speed
// (physics+0x384, about km/h / 218). Below 1, car+0x44 cuts acceleration. So drifting past the slip limit
// above the speed limit costs acceleration; both limits depend only on the car.
//
// The recorder writes, 20 times a second, a CarLogHeader then the car and physics objects to the file named by
// LINDBERGH_CARLOG; F12 marks a moment.
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "flowControl.h"
#include "idCar.h"
#include "log.h"

extern const unsigned char LiberationMonoRegular_ttf[];
extern const unsigned int LiberationMonoRegular_ttf_length;
extern SDL_Window *sdlWindow;

#define MAX_CARS 4
#define CAR_SLIP 0x40
#define CAR_PENALTY 0x44

static const IdCarAddresses *addr;
static void (*execOriginal)(void *car);
static uint8_t *cars[MAX_CARS];
static double carSeen[MAX_CARS];

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static float f32(const void *p, size_t offset)
{
    float v;
    memcpy(&v, (const uint8_t *)p + offset, sizeof(v));
    return v;
}

static void execHook(void *car)
{
    double t = now();
    for (int i = 0; i < MAX_CARS; i++)
    {
        if (cars[i] == car || cars[i] == NULL || t - carSeen[i] > 1.0)
        {
            cars[i] = car;
            carSeen[i] = t;
            break;
        }
    }
    execOriginal(car);
}

// ---- Recorder ----

typedef struct
{
    uint32_t magic; // "CLOG"
    uint32_t car;   // slot the car was seen in
    uint32_t object;
    uint32_t marked; // F12 held
    double time;     // seconds since logging started
} CarLogHeader;

#define LOG_CAR_SIZE 0x1124
#define LOG_PHYSICS_SIZE 0x5fc

static void *logThread(void *arg)
{
    FILE *file = arg;
    Display *display = XOpenDisplay(NULL);
    KeyCode f12 = display ? XKeysymToKeycode(display, XK_F12) : 0;
    double start = now();
    static uint8_t buffer[LOG_CAR_SIZE + LOG_PHYSICS_SIZE];

    for (;;)
    {
        usleep(50000);
        double t = now();
        char keys[32] = {0};
        if (display)
            XQueryKeymap(display, keys);
        uint32_t marked = f12 && (keys[f12 / 8] & (1 << (f12 % 8)));

        for (int i = 0; i < MAX_CARS; i++)
        {
            // Only cars updated in the last 0.2 s, so a car freed after a race is never read.
            uint8_t *car = cars[i];
            if (car == NULL || t - carSeen[i] > 0.2)
                continue;
            memcpy(buffer, car, LOG_CAR_SIZE);
            void *physics = *(void **)(buffer + addr->physics);
            if (physics)
                memcpy(buffer + LOG_CAR_SIZE, physics, LOG_PHYSICS_SIZE);
            else
                memset(buffer + LOG_CAR_SIZE, 0, LOG_PHYSICS_SIZE);
            CarLogHeader header = {0x474f4c43, i, (uint32_t)(uintptr_t)car, marked, t - start};
            fwrite(&header, sizeof(header), 1, file);
            fwrite(buffer, sizeof(buffer), 1, file);
        }
        fflush(file);
    }
    return NULL;
}

// ---- Penalty display ----

static TTF_Font *hudFont;
static struct
{
    int active;
    double start, end;
    float entryKmh, limitKmh, maxSlip, minFactor;
} penalty;

static void drawLine(const char *text, int x, int y, SDL_Color color)
{
    SDL_Surface *rendered = TTF_RenderText_Blended(hudFont, text, 0, color);
    if (rendered == NULL)
        return;
    SDL_Surface *rgba = SDL_ConvertSurface(rendered, SDL_PIXELFORMAT_ABGR8888); // RGBA bytes
    SDL_DestroySurface(rendered);
    if (rgba == NULL)
        return;
    int width, height;
    SDL_GetWindowSizeInPixels(sdlWindow, &width, &height);
    glWindowPos2i(x, height - y);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, rgba->pitch / 4);
    glDrawPixels(rgba->w, rgba->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba->pixels);
    SDL_DestroySurface(rgba);
}

void drawIdPenaltyHud(void)
{
    if (addr == NULL || !getConfig()->idPenaltyHud)
        return;
    double t = now();
    // The first car still being updated: the race intro and the race can use different car objects.
    uint8_t *car = NULL;
    for (int i = 0; i < MAX_CARS && car == NULL; i++)
        if (cars[i] != NULL && t - carSeen[i] < 0.2)
            car = cars[i];
    if (car == NULL)
        return;
    uint8_t *physics = *(uint8_t **)(car + addr->physics);
    int category = *(int *)(car + addr->category);
    if (physics == NULL || category < 0 || category >= 12)
        return;

    float kmh = f32(physics, addr->speed) * 3.6f;
    float speed = f32(physics, addr->speed + 0xc);
    float slip = f32(car, CAR_SLIP);
    float factor = f32(car, CAR_PENALTY);
    float slipLimit = -*(float *)addr->slipScale * ((float *)addr->slipTable)[category];
    float speedLimit = -*(float *)addr->speedScale * ((float *)addr->speedTable)[category];
    static float kmhPerSpeed = 218.0f; // the game's normalised speed is close to linear in km/h
    if (speed > 0.1f)
        kmhPerSpeed = kmh / speed;
    float limitKmh = speedLimit * kmhPerSpeed;

    if (factor < 1.0f)
    {
        if (!penalty.active)
        {
            penalty.active = 1;
            penalty.start = t;
            penalty.entryKmh = kmh;
            penalty.limitKmh = limitKmh;
            penalty.maxSlip = slip;
            penalty.minFactor = factor;
        }
        if (slip > penalty.maxSlip)
            penalty.maxSlip = slip;
        if (factor < penalty.minFactor)
            penalty.minFactor = factor;
    }
    else if (penalty.active)
    {
        penalty.active = 0;
        penalty.end = t;
    }

    if (hudFont == NULL)
    {
        if (!TTF_WasInit() && !TTF_Init())
            return;
        int width, height;
        SDL_GetWindowSizeInPixels(sdlWindow, &width, &height);
        hudFont = TTF_OpenFontIO(SDL_IOFromConstMem(LiberationMonoRegular_ttf, LiberationMonoRegular_ttf_length), true,
                                 height / 40.0f);
        if (hudFont == NULL)
            return;
    }

    GLint program, drawFramebuffer, unpackBuffer, rowLength, alignment, activeTexture;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLength);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    // The game's interface leaves fixed-function state behind (texturing, fog, masks...) that also applies to
    // glDrawPixels fragments, so everything that could hide the text is reset here and restored after.
    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_PIXEL_MODE_BIT | GL_TEXTURE_BIT | GL_FOG_BIT);
    glUseProgram(0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    for (int unit = 0; unit < 8; unit++)
    {
        glActiveTexture(GL_TEXTURE0 + unit);
        glDisable(GL_TEXTURE_1D);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_TEXTURE_3D);
        glDisable(GL_TEXTURE_CUBE_MAP);
    }
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_FOG);
    glDisable(GL_COLOR_LOGIC_OP);
    // The game's Cg shaders run as assembly programs, which glUseProgram(0) does not switch off.
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDisable(GL_FRAGMENT_PROGRAM_ARB);
    glDisable(GL_FRAGMENT_PROGRAM_NV);
    glDisable(GL_VERTEX_PROGRAM_NV);
    glDrawBuffer(GL_BACK);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glPixelTransferi(GL_MAP_COLOR, GL_FALSE);
    glPixelTransferf(GL_RED_SCALE, 1.0f);
    glPixelTransferf(GL_GREEN_SCALE, 1.0f);
    glPixelTransferf(GL_BLUE_SCALE, 1.0f);
    glPixelTransferf(GL_ALPHA_SCALE, 1.0f);
    glPixelTransferf(GL_RED_BIAS, 0.0f);
    glPixelTransferf(GL_GREEN_BIAS, 0.0f);
    glPixelTransferf(GL_BLUE_BIAS, 0.0f);
    glPixelTransferf(GL_ALPHA_BIAS, 0.0f);
    glPixelZoom(1.0f, -1.0f); // SDL surfaces are top-down
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    int line = TTF_GetFontLineSkip(hudFont), x = line, y = line;
    SDL_Color white = {255, 255, 255, 255}, red = {255, 70, 70, 255}, yellow = {255, 220, 80, 255};
    char text[160];
    snprintf(text, sizeof(text), "Drift limit %3.0f km/h   now %3.0f km/h   slip %2.0f/%2.0f deg", limitKmh, kmh,
             slip * 57.2958f, slipLimit * 57.2958f);
    drawLine(text, x, y, kmh > limitKmh && slip > slipLimit * 0.8f ? yellow : white);
    y += line;
    if (penalty.active)
    {
        snprintf(text, sizeof(text), "PENALTY  -%.0f%% acceleration", (1.0f - factor) * 100.0f);
        drawLine(text, x, y, red);
    }
    else if (penalty.end > 0 && t - penalty.end < 6.0)
    {
        snprintf(text, sizeof(text), "Penalty: %.0f km/h (limit %.0f), slip %.0f deg, up to -%.0f%% for %.1f s",
                 penalty.entryKmh, penalty.limitKmh, penalty.maxSlip * 57.2958f, (1.0f - penalty.minFactor) * 100.0f,
                 penalty.end - penalty.start);
        drawLine(text, x, y, red);
    }

    glPopAttrib();
    glPixelStorei(GL_UNPACK_ROW_LENGTH, rowLength);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFramebuffer);
    glUseProgram(program);
    glActiveTexture(activeTexture);
}

void startIdCar(const IdCarAddresses *addresses)
{
    const char *path = getenv("LINDBERGH_CARLOG");
    int logging = path != NULL && *path != '\0';
    if (!logging && !getConfig()->idPenaltyHud)
        return;
    addr = addresses;
    execOriginal = trampolineHook((void *)addr->execMoriCar, execHook, addr->prologueSize);
    if (logging)
    {
        FILE *file = fopen(path, "wb");
        if (file == NULL)
        {
            log_error("Car log: cannot open %s\n", path);
            return;
        }
        pthread_t thread;
        pthread_create(&thread, NULL, logThread, file);
        log_info("Car log: writing to %s (F12 marks a moment)\n", path);
    }
}
