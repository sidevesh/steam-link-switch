#pragma once
void SDL_SendTouch(Uint64 ts, SDL_TouchID id, SDL_FingerID finger, SDL_Window *w, SDL_EventType type, float x, float y, float pressure);
void SDL_SendTouchMotion(Uint64 ts, SDL_TouchID id, SDL_FingerID finger, SDL_Window *w, float x, float y, float pressure);
