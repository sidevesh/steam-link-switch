// Gets decoded video onto the screen through Steam Link's own renderer.
//
// On Android the stream's picture is an "external" GL texture that libmain creates with SDL and
// Java fills from the decoder (SurfaceTexture.updateTexImage). Here that texture is made an ordinary
// NV12 texture and updateVideoTexture uploads the newest decoded frame into it, so libmain still does
// all layout and overlay drawing. The PC's mouse cursor, drawn by Java on Android, is drawn on top.
#pragma once
#include <SDL3/SDL.h>

#include "shim/shim_jni.h"

void presenter_fill_ops(JniHostOps *ops);

// Stand-ins for the guest's SDL calls.
SDL_Texture *presenter_create_texture(SDL_Renderer *r, SDL_PixelFormat format, SDL_TextureAccess access, int w, int h);
void presenter_destroy_texture(SDL_Texture *t);
bool presenter_render_present(SDL_Renderer *r);
