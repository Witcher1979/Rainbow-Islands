#ifndef RI_GPU_H
#define RI_GPU_H
/* GPU picture shaders (OpenGL renderer only). mode: 1 sharp bilinear, 2 CRT, 3 CRT curved. */
int gpu_init(SDL_Renderer *ren, char *err, int errn);                       /* 1 = ready */
int gpu_draw(SDL_Renderer *ren, SDL_Texture *tex, int tex_w, int tex_h, SDL_Rect dst, int mode);  /* 1 = drawn */
#endif
