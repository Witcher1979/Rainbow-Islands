/* TEST ONLY: minimal SDL2 declarations so the front end can be compiled against libSDL2-2.0.so.0 in an
   environment without SDL2 development headers. Real builds use <SDL.h>. Values match SDL 2.x. */
#include <stdint.h>
typedef struct SDL_Window SDL_Window; typedef struct SDL_Renderer SDL_Renderer; typedef struct SDL_Texture SDL_Texture;
typedef struct _SDL_GameController SDL_GameController;
typedef struct { int x, y, w, h; } SDL_Rect;
typedef struct { int scancode; int32_t sym; uint16_t mod; uint32_t unused; } SDL_Keysym;
typedef struct { uint32_t type, timestamp, windowID; uint8_t state, repeat, padding2, padding3; SDL_Keysym keysym; } SDL_KeyboardEvent;
typedef struct { uint32_t type, timestamp; int32_t which; } SDL_ControllerDeviceEvent;
typedef struct { uint32_t type, timestamp; char *file; uint32_t windowID; } SDL_DropEvent;
typedef union { uint32_t type; SDL_KeyboardEvent key; SDL_ControllerDeviceEvent cdevice; SDL_DropEvent drop; uint8_t padding[56]; } SDL_Event;
#define SDL_INIT_TIMER 0x1u
#define SDL_INIT_VIDEO 0x20u
#define SDL_INIT_AUDIO 0x10u
#define AUDIO_S16SYS 0x8010
#define SDL_INIT_GAMECONTROLLER 0x2000u
#define SDL_WINDOWPOS_CENTERED 0x2FFF0000u
#define SDL_WINDOW_RESIZABLE 0x20u
#define SDL_WINDOW_FULLSCREEN 0x1u
#define SDL_WINDOW_FULLSCREEN_DESKTOP 0x1001u
#define SDL_RENDERER_ACCELERATED 0x2u
#define SDL_PIXELFORMAT_RGB24 0x17101803u
#define SDL_PIXELFORMAT_ARGB8888 0x16362004u
#define SDL_TEXTUREACCESS_STREAMING 1
#define SDL_TEXTUREACCESS_TARGET 2
typedef enum { SDL_ScaleModeNearest, SDL_ScaleModeLinear, SDL_ScaleModeBest } SDL_ScaleMode;
int SDL_SetTextureScaleMode(SDL_Texture *, SDL_ScaleMode); int SDL_SetRenderTarget(SDL_Renderer *, SDL_Texture *); int SDL_RenderTargetSupported(SDL_Renderer *);
#define SDL_QUIT 0x100
#define SDL_KEYDOWN 0x300
#define SDL_KEYUP 0x301
#define SDL_CONTROLLERDEVICEADDED 0x653
#define SDL_DROPFILE 0x1000
#define SDL_MESSAGEBOX_ERROR 0x10
#define SDL_MESSAGEBOX_WARNING 0x20
typedef uint32_t SDL_AudioDeviceID;
typedef struct { int freq; uint16_t format; uint8_t channels, silence; uint16_t samples, padding; uint32_t size; void (*callback)(void *, uint8_t *, int); void *userdata; } SDL_AudioSpec;
SDL_AudioDeviceID SDL_OpenAudioDevice(const char *, int, const SDL_AudioSpec *, SDL_AudioSpec *, int);
void SDL_PauseAudioDevice(SDL_AudioDeviceID, int); int SDL_QueueAudio(SDL_AudioDeviceID, const void *, uint32_t);
uint32_t SDL_GetQueuedAudioSize(SDL_AudioDeviceID); void SDL_ClearQueuedAudio(SDL_AudioDeviceID); void SDL_CloseAudioDevice(SDL_AudioDeviceID);
typedef struct { uint32_t format; int w, h, refresh_rate; void *driverdata; } SDL_DisplayMode;
int SDL_GetNumDisplayModes(int); int SDL_GetDisplayMode(int, int, SDL_DisplayMode *); int SDL_GetDesktopDisplayMode(int, SDL_DisplayMode *);
int SDL_SetWindowDisplayMode(SDL_Window *, const SDL_DisplayMode *); void SDL_SetWindowSize(SDL_Window *, int, int);
void SDL_SetWindowPosition(SDL_Window *, int, int); int SDL_GetRendererOutputSize(SDL_Renderer *, int *, int *);
void SDL_DestroyTexture(SDL_Texture *); int SDL_SetRenderDrawColor(SDL_Renderer *, uint8_t, uint8_t, uint8_t, uint8_t);
int SDL_RenderSetVSync(SDL_Renderer *, int); int SDL_GetCurrentDisplayMode(int, SDL_DisplayMode *);
SDL_DisplayMode *SDL_GetClosestDisplayMode(int, const SDL_DisplayMode *, SDL_DisplayMode *);
char *SDL_GetBasePath(void); char *SDL_GetPrefPath(const char *, const char *); void SDL_free(void *);
int SDL_ShowSimpleMessageBox(uint32_t, const char *, const char *, SDL_Window *);
typedef struct { uint8_t major, minor, patch; } SDL_version;
typedef struct { const char *name; uint32_t flags, num_texture_formats, texture_formats[16]; int max_texture_width, max_texture_height; } SDL_RendererInfo;
void SDL_GetVersion(SDL_version *); int SDL_GetRendererInfo(SDL_Renderer *, SDL_RendererInfo *);
const char *SDL_GetCurrentVideoDriver(void); const char *SDL_GetCurrentAudioDriver(void);
void SDL_SetMainReady(void); int SDL_Init(uint32_t); const char *SDL_GetError(void); int SDL_SetHint(const char *, const char *);
SDL_Window *SDL_CreateWindow(const char *, int, int, int, int, uint32_t);
SDL_Renderer *SDL_CreateRenderer(SDL_Window *, int, uint32_t);
int SDL_RenderSetLogicalSize(SDL_Renderer *, int, int);
SDL_Texture *SDL_CreateTexture(SDL_Renderer *, uint32_t, int, int, int);
int SDL_NumJoysticks(void); int SDL_IsGameController(int); SDL_GameController *SDL_GameControllerOpen(int);
int16_t SDL_GameControllerGetAxis(SDL_GameController *, int); uint8_t SDL_GameControllerGetButton(SDL_GameController *, int);
uint64_t SDL_GetPerformanceFrequency(void); uint64_t SDL_GetPerformanceCounter(void); void SDL_Delay(uint32_t);
void SDL_SetWindowTitle(SDL_Window *, const char *); int SDL_PollEvent(SDL_Event *); int SDL_SetWindowFullscreen(SDL_Window *, uint32_t);
const uint8_t *SDL_GetKeyboardState(int *);
int SDL_UpdateTexture(SDL_Texture *, const SDL_Rect *, const void *, int);
int SDL_RenderClear(SDL_Renderer *); int SDL_RenderCopy(SDL_Renderer *, SDL_Texture *, const SDL_Rect *, const SDL_Rect *);
void SDL_RenderPresent(SDL_Renderer *); void SDL_Quit(void);
void *SDL_GL_GetProcAddress(const char *); int SDL_GL_BindTexture(SDL_Texture *, float *, float *); int SDL_GL_UnbindTexture(SDL_Texture *);
int SDL_RenderFlush(SDL_Renderer *); void SDL_DestroyRenderer(SDL_Renderer *); int SDL_RenderReadPixels(SDL_Renderer *, const SDL_Rect *, uint32_t, void *, int);
