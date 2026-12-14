#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

extern bool th6_drew_frame;
void th6_draw_pass();
extern unsigned char* th6_time_stopped;
void th6_player_measure();
void th6_shots_measure();
void th6_lasers_measure();
void th6_project(float t, bool interpolateBulletsAndLasers, bool interpolatePlayerBody, bool interpolatePlayerShots);
void th6_restore_positions(bool interpolateBulletsAndLasers, bool interpolatePlayerBody, bool interpolatePlayerShots);

void th6_begin_game_draw();
