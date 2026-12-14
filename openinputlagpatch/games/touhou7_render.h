#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

extern bool th7_drew_frame;
void* th7_texture_manager();
void th7_draw_pass();
void th7_player_measure();
void th7_shots_measure();
void th7_lasers_measure();
void th7_project(float t, bool interpolateBulletsAndLasers, bool interpolatePlayerBody, bool interpolatePlayerShots);
void th7_restore_positions(bool interpolateBulletsAndLasers, bool interpolatePlayerBody, bool interpolatePlayerShots);

void th7_begin_game_draw();
