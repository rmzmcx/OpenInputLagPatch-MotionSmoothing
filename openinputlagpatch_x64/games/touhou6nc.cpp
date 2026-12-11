#include <Windows.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "common.h"
#include "config.h"
#include "d3d11_hook.h"
#include "imgui_overlay_x64.h"
#include "limiter.h"
#include "patch_util.h"
#include "player_interpolation.h"
#include "tool_state_x64.h"
#include "touhou6nc.h"
#include "x64_config.h"
#include "x64_games.h"
#ifdef OILP_UI_TEXT_EDITOR
#include "editor_input_x64.h"
#endif

namespace {
uintptr_t kRenderChainRva;
uintptr_t kUpdateChainRva;
uintptr_t kScreenFlipRva;
uintptr_t kPresentWrapperRva;
uintptr_t kPresentCallRva;
uintptr_t kFrameRenderCallRva;
uintptr_t kGameUpdateCallRva;
uintptr_t kFrameComposeCallRva;
uintptr_t kFrameComposeRva;
uintptr_t kFrameFinishCallRva;
uintptr_t kFrameFinishAltCallRva;
uintptr_t kGameFrameLimiterRva;
uintptr_t kAfterGameFrameLimiterRva;
uintptr_t kFactory2SwapChainCallRva;
uintptr_t kFactory2SwapChainAltCallRva;
uintptr_t kFactory1SwapChainCallRva;
uintptr_t kFactory2SwapChainWrapperRva;
uintptr_t kFactory1SwapChainWrapperRva;
uintptr_t kDxgiFactoryObjectRva;
uintptr_t kD3d11DeviceObjectRva;
uintptr_t kScreenChangeModeRva;
uintptr_t kReplayIndicatorRva;
uintptr_t kReplayRateTextPatchRva;
uintptr_t kReplayRateBranchRva;
uintptr_t kReplayRateColorRva;
uintptr_t kReplayRateGlyphRva;
uintptr_t kReplayRateDotsRva;
constexpr uintptr_t kReplayRateDotsTargetRva = 0x4E276;
uintptr_t kHudTextFlushCallRva;
uintptr_t kHudTextFlushRva;
uintptr_t kAsciiManagerRva;
constexpr uintptr_t kAsciiColorOffset = 0x52CC;
constexpr uintptr_t kAsciiQueueCountOffset = 0x7BC8;
uintptr_t kDrawAsciiTextRva;
uintptr_t kGameModeRva;
uintptr_t kScreenRegionRva;
constexpr uint32_t kMenuMode = 1;
constexpr uint32_t kGameplayMode = 2;
uintptr_t kInputStateRva;
uintptr_t kReplayControllerRva;
uintptr_t kReplayVersionRva;
constexpr size_t kReplayActiveOffset = 8;
uintptr_t kReplayModeRva;
uintptr_t kReplaySpeedBlockedRva;
// v1.08 uses this as a pause/menu state; 1 also occurs during normal
// replay/gameplay, so only values >= 2 block extra-frame projection.
uintptr_t kGameUpdatesBlockedRva;
// Current-group time-stop byte; the old simulation uses 0x59EEB9.
uintptr_t kTimeStopRva;
uintptr_t kBulletUpdateBlockedRva;
uintptr_t kInputUpdateRva;
uintptr_t kInputUpdateCallRva;
uintptr_t kInputTaskRva;
uintptr_t kReplayFastLoopCompareRva;
uintptr_t kReplayFastLoopBranchRva;
uintptr_t kReplayFastLoopImmediateRva;
uintptr_t kReplayFastCallRva;
constexpr uint32_t kInputFocusMask = 0x4;
constexpr uint32_t kInputShootMask = 0x8000;
constexpr uint32_t kReplayInputMask = 0x3FF;
constexpr uintptr_t kReplayNextFrameOffset = 0x30;
constexpr size_t kReplayRecordSize = 12;
uintptr_t kThpracShiftHeldRva;
uintptr_t kThpracFarTriggerHeldRva;
uintptr_t kFpsLimiterConstantRva;
uintptr_t kAudioStreamRva;
uintptr_t kAudioLoopFlagRva;
uintptr_t kAudioLoopPointsFlagRva;
uintptr_t kAudioLoopPointsRva;
uintptr_t kAudioPositionRva;
uintptr_t kAudioLengthRva;
uintptr_t kAudioSeekRva;
constexpr int64_t kAudioBytesPerGameFrame = 800;
uintptr_t kNativeFpsTextRva;
uintptr_t kNativeFpsCounterRva;
uintptr_t kNativeFpsWindowStartRva;
uintptr_t kNativeFpsLostFastRva;
uintptr_t kNativeFpsLostSlowRva;
uintptr_t kPlayerStateRva;
constexpr uintptr_t kPlayerX = 30512;
constexpr uintptr_t kPlayerY = 30516;
uintptr_t kPlayerLeftLevelRva;
uintptr_t kPlayerTopLevelRva;
uintptr_t kPlayerWidthLevelRva;
uintptr_t kPlayerHeightLevelRva;
constexpr uintptr_t kPlayerStateOffset = 0x7898;
constexpr uintptr_t kPlayerMoveMultiplierX = 0x7710;
constexpr uintptr_t kPlayerMoveMultiplierY = 0x7714;
constexpr uintptr_t kPlayerSpeed = 0x7860;
constexpr uintptr_t kPlayerFocusSpeed = 0x7864;
constexpr uintptr_t kPlayerDiagonal = 0x7868;
constexpr uintptr_t kPlayerFocusDiagonal = 0x786C;
constexpr uintptr_t kPlayerOptionsOffset = 0x7880;
constexpr size_t kPlayerOptionSize = 12;
constexpr uintptr_t kPlayerOptionsVisible = 0x79F8;
constexpr uintptr_t kPlayerShotsOffset = 0x410;
constexpr unsigned int kPlayerShotCount = 80;
constexpr size_t kPlayerShotSize = 0x170;
constexpr uintptr_t kPlayerShotStateOffset = 0x10;
constexpr uintptr_t kPlayerShotTypeOffset = 0x12;
constexpr uintptr_t kPlayerShotDrawPositionOffset = 0xE0;
constexpr uintptr_t kPlayerShotLogicalPositionOffset = 0x13C;
constexpr float kPlayerMaxStep = 48.0f;
constexpr float kPlayerShotMaxStep = 16.0f;
uintptr_t kLaserSlotsRva;
constexpr unsigned int kLaserSlotCount = 64;
constexpr size_t kLaserSlotSize = 0x298;
constexpr uintptr_t kLaserWidthOffset = 0x04;
constexpr uintptr_t kLaserStartOffset = 0x10;
constexpr uintptr_t kLaserEndOffset = 0x14;
constexpr uintptr_t kLaserAngleOffset = 0x260;
constexpr uintptr_t kLaserSpriteOffset = 0x264;
constexpr uintptr_t kLaserActiveOffset = 0x274;
constexpr uintptr_t kLaserPositionOffset = 0x278;
constexpr uintptr_t kLaserStateOffset = 0x290;
constexpr unsigned int kLaserFieldCount = 6;
constexpr float kLaserMaxStep = 48.0f;
constexpr float kLaserMaxAngleStep = 0.7853981634f;
uintptr_t kBulletSlotsRva;
constexpr unsigned int kBulletSlotCount = 640;
constexpr size_t kBulletSlotSize = 0x620;
constexpr uintptr_t kBulletVelocityOffset = 0x08;
constexpr uintptr_t kBulletPositionOffset = 0x30;
constexpr uintptr_t kBulletStateOffset = 0x44;
constexpr uint16_t kBulletStateInactive = 0;
constexpr uint16_t kBulletStateSpawningFast = 2;
constexpr uint16_t kBulletStateSpawningNormal = 3;
constexpr uint16_t kBulletStateSpawningSlow = 4;
constexpr uint16_t kBulletStateDespawning = 5;
constexpr unsigned int kDiagFrameCapacity = 300;
constexpr unsigned int kMaxExtraPresentations = 32;
uintptr_t kLogicStateRegions[10][2];
size_t kLogicStateSize;

bool kInlineRenderChain;
uintptr_t kInlineRenderSkipRva;
uintptr_t kInlineRenderResumeRva;
uint8_t kReplayIndicatorStolenBytes;
uint8_t kReplayFastCompareExpected[8];
uint8_t kReplayFastBranchExpected[8];
uint8_t kReplayFastCompareSize;
uint8_t kReplayFastBranchSize;
uint8_t kReplayFastBranchOffset;
bool kInputUpdateIsDetour;
X64Game game_version;

struct ThpracInterpolationVersion {
	const char* sha256;
	uintptr_t game_gui_progress_rva;
};

constexpr ThpracInterpolationVersion kThpracInterpolationVersions[] = {
	{
		"8355cf6731fbbc86c76044a632e5e8c4eeefdb54a10489c7ab83273aa4e11c3b",
		0x183D20,
	},
};

void configure_th06nc_version(X64Game game) {
	game_version = game;
	for (auto& region : kLogicStateRegions) {
		region[0] = 0;
		region[1] = 0;
	}
	kGameUpdatesBlockedRva = 0;
	kTimeStopRva = 0;
	if (game == X64Game::Th06ncV108) {
		kRenderChainRva = 0x26900;
		kUpdateChainRva = 0x26730;
		kScreenFlipRva = 0xE0150;
		kPresentWrapperRva = 0x2B0990;
		kPresentCallRva = 0x2AC74C;
		kFrameRenderCallRva = 0x2A1BE;
		kGameUpdateCallRva = 0x2A042;
		kFrameComposeCallRva = 0x2A1C3;
		kFrameComposeRva = 0x26DB0;
		kFrameFinishCallRva = 0x26F2D;
		kFrameFinishAltCallRva = 0x26F6F;
		kGameFrameLimiterRva = 0x26F3F;
		kAfterGameFrameLimiterRva = 0x271BD;
		kFactory2SwapChainCallRva = 0x2A5308;
		kFactory2SwapChainAltCallRva = 0x2A5358;
		kFactory1SwapChainCallRva = 0x2A5761;
		kFactory2SwapChainWrapperRva = 0x2B10D0;
		kFactory1SwapChainWrapperRva = 0x2B1480;
		kDxgiFactoryObjectRva = 0xB57468;
		kD3d11DeviceObjectRva = 0xAEC230;
		kScreenChangeModeRva = 0xDCCC0;
		kReplayIndicatorRva = 0x4DF20;
		kReplayRateTextPatchRva = 0x4E106;
		kReplayRateBranchRva = 0x4E08F;
		kReplayRateColorRva = 0x4E027;
		kReplayRateGlyphRva = 0x4E15D;
		kReplayRateDotsRva = 0x4E1FD;
		kHudTextFlushCallRva = 0x398C1;
		kHudTextFlushRva = 0x5570;
		kAsciiManagerRva = 0x47F5A0;
		kDrawAsciiTextRva = 0x5780;
		kGameModeRva = 0x48E1A0;
		kScreenRegionRva = 0x48E240;
		kInputStateRva = 0xC15B40;
		kReplayControllerRva = 0xC15B20;
		kReplayVersionRva = 0xF7800C;
		kReplayModeRva = 0xC159EC;
		kReplaySpeedBlockedRva = 0;
		kGameUpdatesBlockedRva = 0x48E66C;
		kTimeStopRva = 0x48F349;
		kBulletUpdateBlockedRva = 0;
		kInputUpdateRva = 0xA5B0;
		kInputUpdateCallRva = 0;
		kInputTaskRva = 0x5AE50;
		kReplayFastLoopCompareRva = 0x2A102;
		kReplayFastLoopBranchRva = 0x2A105;
		kReplayFastCallRva = 0x2A0E9;
		// Reserved for a future thprac build that registers v1.08.
		// Do not reuse the v1.07 Shift/trigger globals on this layout.
		kThpracShiftHeldRva = 0;
		kThpracFarTriggerHeldRva = 0;
		kFpsLimiterConstantRva = 0xF78310;
		kAudioStreamRva = 0x48DB8C;
		kAudioLoopFlagRva = 0x48DB9C;
		kAudioLoopPointsFlagRva = 0x48DB9D;
		kAudioLoopPointsRva = 0x48DBA0;
		kAudioPositionRva = 0x111780;
		kAudioLengthRva = 0x111D00;
		kAudioSeekRva = 0x1166A0;
		kNativeFpsTextRva = 0xF78610;
		kNativeFpsCounterRva = 0xF79484;
		kNativeFpsWindowStartRva = 0xF821B8;
		kNativeFpsLostFastRva = 0x48E110;
		kNativeFpsLostSlowRva = 0x48E114;
		kPlayerStateRva = 0x594840;
		kPlayerLeftLevelRva = 0x594580;
		kPlayerTopLevelRva = 0x594584;
		kPlayerWidthLevelRva = 0x594588;
		kPlayerHeightLevelRva = 0x59458C;
		kLaserSlotsRva = 0x584638;
		kBulletSlotsRva = 0x48F628;
		// Ranges follow the v1.08 initialization/clearing code:
		// sub_1400767C0 clears the enemy manager (0x48F620, 0xF5010),
		// the laser manager (0x584638, 0x10108), and sub_140083D40
		// clears the player context (0x594840, 0xA2B0). The scene block
		// ends where the enemy manager starts; the HUD text object's
		// queue starts at +0x7BC8 and has 256 entries of 0x60 bytes.
		kLogicStateRegions[0][0] = 0x48F620;
		kLogicStateRegions[0][1] = 0xF5010;
		kLogicStateRegions[1][0] = 0x584638;
		kLogicStateRegions[1][1] = 0x10108;
		kLogicStateRegions[2][0] = 0x594840;
		kLogicStateRegions[2][1] = 0xA2B0;
		kLogicStateRegions[3][0] = 0x48DFC0;
		kLogicStateRegions[3][1] = 0x1660;
		kLogicStateRegions[4][0] = 0x47F5A0;
		kLogicStateRegions[4][1] = 0xDBC8;
		// The old simulation owns a parallel player/manager group. Keep
		// both groups in the snapshot so the active group can be selected
		// per replay without losing the other group's state.
		kLogicStateRegions[5][0] = 0x59F190;
		kLogicStateRegions[5][1] = 0xF5010;
		kLogicStateRegions[6][0] = 0x6941A8;
		kLogicStateRegions[6][1] = 0x10108;
		kLogicStateRegions[7][0] = 0x6A4330;
		kLogicStateRegions[7][1] = 0xA2B0;
		kInlineRenderChain = false;
		kInlineRenderSkipRva = 0;
		kInlineRenderResumeRva = 0;
		kReplayIndicatorStolenBytes = 9;
		kReplayFastCompareExpected[0] = 0x83;
		kReplayFastCompareExpected[1] = 0xFF;
		kReplayFastCompareExpected[2] = 0x07;
		kReplayFastCompareSize = 3;
		kReplayFastBranchExpected[0] = 0x0F;
		kReplayFastBranchExpected[1] = 0x8C;
		kReplayFastBranchSize = 2;
		kReplayFastBranchOffset = 0;
		kInputUpdateIsDetour = true;
	} else if (game == X64Game::Th06ncV107b) {
		kRenderChainRva = 0;
		kUpdateChainRva = 0x3D700;
		kScreenFlipRva = 0x97150;
		kPresentWrapperRva = 0x271DA0;
		kPresentCallRva = 0x25C101;
		kFrameRenderCallRva = 0x3D9FD;
		kGameUpdateCallRva = 0x3D8EF;
		kFrameComposeCallRva = 0x3DB06;
		kFrameComposeRva = 0x3DB50;
		kFrameFinishCallRva = 0x3DC77;
		kFrameFinishAltCallRva = 0;
		kGameFrameLimiterRva = 0x3DC7C;
		kAfterGameFrameLimiterRva = 0x3DDC1;
		kFactory2SwapChainCallRva = 0x254FAF;
		kFactory2SwapChainAltCallRva = 0;
		kFactory1SwapChainCallRva = 0x2551DD;
		kFactory2SwapChainWrapperRva = 0x2724E0;
		kFactory1SwapChainWrapperRva = 0x272810;
		kDxgiFactoryObjectRva = 0x9FCC78;
		kD3d11DeviceObjectRva = 0x9FCC98;
		kScreenChangeModeRva = 0x93D30;
		kReplayIndicatorRva = 0x6D330;
		kReplayRateTextPatchRva = 0x6D4A6;
		kReplayRateBranchRva = 0;
		kReplayRateColorRva = 0;
		kReplayRateGlyphRva = 0;
		kReplayRateDotsRva = 0;
		kHudTextFlushCallRva = 0;
		kHudTextFlushRva = 0;
		kAsciiManagerRva = 0x429270;
		kDrawAsciiTextRva = 0xA1D0;
		kGameModeRva = 0xC6DFBC;
		kScreenRegionRva = 0xC6E05C;
		kInputStateRva = 0xABAE80;
		kReplayControllerRva = 0xABAE58;
		kReplayVersionRva = 0;
		kReplayModeRva = 0x53D3DC;
		kReplaySpeedBlockedRva = 0x53D400;
		kBulletUpdateBlockedRva = 0x53D409;
		kInputUpdateRva = 0x13E70;
		kInputUpdateCallRva = 0;
		kInputTaskRva = 0x7B7F0;
		kReplayFastLoopCompareRva = 0x3D95C;
		kReplayFastLoopBranchRva = 0x3D917;
		kReplayFastCallRva = 0;
		kThpracShiftHeldRva = 0xC6E1BA;
		kThpracFarTriggerHeldRva = 0x590FBC;
		kFpsLimiterConstantRva = 0xC6E320;
		kAudioStreamRva = 0x5542BC;
		kAudioLoopFlagRva = 0x5542CC;
		kAudioLoopPointsFlagRva = 0x5542CD;
		kAudioLoopPointsRva = 0x5542D0;
		kAudioPositionRva = 0xC66F0;
		kAudioLengthRva = 0xC6C70;
		kAudioSeekRva = 0xCB610;
		kNativeFpsTextRva = 0xC6E3F0;
		kNativeFpsCounterRva = 0xC6E554;
		kNativeFpsWindowStartRva = 0xC75868;
		kNativeFpsLostFastRva = 0xC6DF2C;
		kNativeFpsLostSlowRva = 0xC6DF30;
		kPlayerStateRva = 0x549FF0;
		kPlayerLeftLevelRva = 0x549D30;
		kPlayerTopLevelRva = 0x549D34;
		kPlayerWidthLevelRva = 0x549D38;
		kPlayerHeightLevelRva = 0x549D3C;
		kLaserSlotsRva = 0x52BF08;
		kBulletSlotsRva = 0x436EF8;
		kLogicStateRegions[0][0] = 0x436EF8;
		kLogicStateRegions[0][1] = 0xF5000;
		kLogicStateRegions[1][0] = 0x52BF08;
		kLogicStateRegions[1][1] = 0xA600;
		kLogicStateRegions[2][0] = 0x549FF0;
		kLogicStateRegions[2][1] = 0xA2B8;
		kLogicStateRegions[3][0] = 0xAEE0B0;
		kLogicStateRegions[3][1] = 0x10B000;
		kLogicStateRegions[4][0] = 0xC53460;
		kLogicStateRegions[4][1] = 0x1A728;
		kLogicStateRegions[5][0] = 0xC71740;
		kLogicStateRegions[5][1] = 0x3D18;
		kInlineRenderChain = true;
		kInlineRenderSkipRva = 0x3DA02;
		kInlineRenderResumeRva = 0x3DB06;
		kReplayIndicatorStolenBytes = 11;
		kReplayFastCompareExpected[0] = 0x83;
		kReplayFastCompareExpected[1] = 0xFF;
		kReplayFastCompareExpected[2] = 0x07;
		kReplayFastCompareExpected[3] = 0x7C;
		kReplayFastCompareExpected[4] = 0xAF;
		kReplayFastCompareSize = 5;
		kReplayFastBranchExpected[0] = 0x74;
		kReplayFastBranchExpected[1] = 0x4D;
		kReplayFastBranchSize = 2;
		kReplayFastBranchOffset = 0x4D;
		kInputUpdateIsDetour = true;
	} else {
		kRenderChainRva = 0x3BF70;
		kUpdateChainRva = 0x3BE80;
		kScreenFlipRva = 0x953E0;
		kPresentWrapperRva = 0x26FFF0;
		kPresentCallRva = 0x25A1F1;
		kFrameRenderCallRva = 0x45E91;
		kGameUpdateCallRva = 0x45D82;
		kFrameComposeCallRva = 0x45E96;
		kFrameComposeRva = 0x3C330;
		kFrameFinishCallRva = 0x3C457;
		kFrameFinishAltCallRva = 0;
		kGameFrameLimiterRva = 0x3C45C;
		kAfterGameFrameLimiterRva = 0x3C5A1;
		kFactory2SwapChainCallRva = 0x25333F;
		kFactory2SwapChainAltCallRva = 0;
		kFactory1SwapChainCallRva = 0x25356D;
		kFactory2SwapChainWrapperRva = 0x270730;
		kFactory1SwapChainWrapperRva = 0x270A60;
		kDxgiFactoryObjectRva = 0x9B1CD8;
		kD3d11DeviceObjectRva = 0x9B1CF8;
		kScreenChangeModeRva = 0x91FC0;
		kReplayIndicatorRva = 0x6BC30;
		kReplayRateTextPatchRva = 0x6BE3C;
		kReplayRateBranchRva = 0;
		kReplayRateColorRva = 0;
		kReplayRateGlyphRva = 0;
		kReplayRateDotsRva = 0;
		kHudTextFlushCallRva = 0;
		kHudTextFlushRva = 0;
		kAsciiManagerRva = 0x3DE620;
		kDrawAsciiTextRva = 0x9AA0;
		kGameModeRva = 0xC21D9C;
		kScreenRegionRva = 0xC21E3C;
		kInputStateRva = 0xA6EC60;
		kReplayControllerRva = 0xA6EC38;
		kReplayVersionRva = 0;
		kReplayModeRva = 0x4F278C;
		kReplaySpeedBlockedRva = 0x4F27B0;
		kBulletUpdateBlockedRva = 0x4F27B9;
		kInputUpdateRva = 0x12BE0;
		kInputUpdateCallRva = 0x79D32;
		kInputTaskRva = 0;
		kReplayFastLoopCompareRva = 0x45DDF;
		kReplayFastLoopBranchRva = 0x45DBC;
		kReplayFastCallRva = 0;
		kThpracShiftHeldRva = 0xC21F9A;
		kThpracFarTriggerHeldRva = 0x54601C;
		kFpsLimiterConstantRva = 0xC22100;
		kAudioStreamRva = 0x50966C;
		kAudioLoopFlagRva = 0x50967C;
		kAudioLoopPointsFlagRva = 0x50967D;
		kAudioLoopPointsRva = 0x509680;
		kAudioPositionRva = 0xC4A10;
		kAudioLengthRva = 0xC4F90;
		kAudioSeekRva = 0xC9930;
		kNativeFpsTextRva = 0xC221D0;
		kNativeFpsCounterRva = 0xC2232C;
		kNativeFpsWindowStartRva = 0xC29648;
		kNativeFpsLostFastRva = 0xC21D0C;
		kNativeFpsLostSlowRva = 0xC21D10;
		kPlayerStateRva = 0x4FF3A0;
		kPlayerLeftLevelRva = 0x4FF0E0;
		kPlayerTopLevelRva = 0x4FF0E4;
		kPlayerWidthLevelRva = 0x4FF0E8;
		kPlayerHeightLevelRva = 0x4FF0EC;
		kLaserSlotsRva = 0x4E12B8;
		kBulletSlotsRva = 0x3EC2A8;
		kLogicStateRegions[0][0] = 0x3EC2A8;
		kLogicStateRegions[0][1] = 0xF5000;
		kLogicStateRegions[1][0] = 0x4E12B8;
		kLogicStateRegions[1][1] = 0xA600;
		kLogicStateRegions[2][0] = 0x4FF3A0;
		kLogicStateRegions[2][1] = 0xA2B8;
		kLogicStateRegions[3][0] = 0xAA1E90;
		kLogicStateRegions[3][1] = 0x10B000;
		kLogicStateRegions[4][0] = 0xC07240;
		kLogicStateRegions[4][1] = 0x1A728;
		kLogicStateRegions[5][0] = 0xC25520;
		kLogicStateRegions[5][1] = 0x3D18;
		kInlineRenderChain = false;
		kInlineRenderSkipRva = 0;
		kInlineRenderResumeRva = 0;
		kReplayIndicatorStolenBytes = 9;
		kReplayFastCompareExpected[0] = 0x83;
		kReplayFastCompareExpected[1] = 0xFF;
		kReplayFastCompareExpected[2] = 0x07;
		kReplayFastCompareExpected[3] = 0x7C;
		kReplayFastCompareExpected[4] = 0xB3;
		kReplayFastCompareSize = 5;
		kReplayFastBranchExpected[0] = 0x74;
		kReplayFastBranchExpected[1] = 0x3C;
		kReplayFastBranchSize = 2;
		kReplayFastBranchOffset = 0x3C;
		kInputUpdateIsDetour = false;
	}
	kReplayFastLoopImmediateRva = kReplayFastLoopCompareRva + 2;
	kLogicStateSize = 0;
	for (const auto& region : kLogicStateRegions)
		kLogicStateSize += region[1];
}

uintptr_t game_base;
bool installed;
bool flip_discard_hook_installed;
unsigned int swapchain_creation_path;
HRESULT swapchain_creation_result;
bool replay_indicator_hook_installed;
bool hud_text_flush_hook_installed;
bool update_chain_hook_installed;
bool replay_fast_call_hook_installed;
bool transition_gate_installed;
bool input_update_hook_installed;
bool replay_fast_rate_hook_installed;
bool logic_update_hook_installed;
bool replay_rate_text_patch_installed;
bool replay_slow_native_ready;
bool thprac_compatibility_ready;
bool thprac_interpolation_checked;
bool practice_tool_loaded;
bool input_task_hook_installed;
HMODULE thprac_module;
char* replay_rate_text;
int32_t replay_rate_text_original_displacement;
uint8_t replay_fast_branch_original[2];
uint8_t replay_fast_rate_applied;
bool logic_update_ran;
uint32_t slow_text_draw_calls;
uint32_t native_slow_draw_calls;
uint32_t slow_text_queue_before;
uint32_t slow_text_queue_after;
uint32_t live_input_state;
uint32_t physical_input_state;
uint64_t logic_updates_this_frame;
uint32_t current_frame_updates;
uint32_t current_frame_extras_requested;
uint32_t current_frame_extras_presented;
uint32_t current_frame_bullets_projected;
uint32_t current_frame_lasers_projected;
uint32_t current_frame_player_shots_projected;
uint32_t current_frame_state_restores;
bool current_frame_player_projected;
uint64_t interpolation_extra_count;
uint64_t total_logic_updates;
uint64_t extra_logic_updates;
double interpolation_presentation_owed;
double interpolation_last_rate;
double interpolation_last_game_fps;
bool extra_presentation_active;
bool extra_render_active;
bool render_chain_transitioned;
LARGE_INTEGER normal_presentation_base;
bool game_foreground;
bool game_foreground_known;

double replay_slow_credit;
double replay_slow_debt;
bool replay_slow_active;
int replay_slow_stream = -1;
int64_t replay_slow_bgm_start = -1;
int64_t replay_slow_frames;
int64_t replay_slow_ticks;
int64_t replay_last_bgm_position = -1;
int64_t replay_last_bgm_target = -1;

struct DiagFrame {
	LARGE_INTEGER present;
	uint32_t game_mode;
	uint32_t updates;
	uint32_t extras_requested;
	uint32_t extras_presented;
	uint32_t bullets_projected;
	uint32_t lasers_projected;
	uint32_t player_shots_projected;
	uint32_t state_restores;
	bool player_projected;
	bool update_ran;
	bool replay_slow;
};

DiagFrame diag_frames[kDiagFrameCapacity];
uint64_t diag_frame_count;
bool diag_key_down;
LARGE_INTEGER diag_frequency;
LARGE_INTEGER diag_start;
LARGE_INTEGER logic_measure_start;

using FrameComposeFunction = uintptr_t(__fastcall*)();
FrameComposeFunction frame_compose_original;
bool frame_compose_hook_installed;
uint8_t* logic_state_snapshot;
uint64_t logic_state_snapshot_hash;

struct ProjectedBullet {
	uint8_t* slot;
	uint8_t original_position[12];
};

ProjectedBullet projected_bullets[kBulletSlotCount];
unsigned int projected_bullet_count;

struct MeasuredStep {
	float last_x;
	float last_y;
	float step_x;
	float step_y;
	bool known;
};

struct PlayerShotMotion {
	MeasuredStep step;
	float last_logical_x;
	float last_logical_y;
	uint16_t last_type;
	bool active_last;
};

struct PlayerDiagnostic {
	uint32_t input;
	float position_x;
	float position_y;
	float measured_x;
	float measured_y;
	float option_x[2];
	float option_y[2];
	float option_step_x[2];
	float option_step_y[2];
	float speed;
	float focus_speed;
	float diagonal;
	float focus_diagonal;
	float multiplier_x;
	float multiplier_y;
	float min_x;
	float max_x;
	float min_y;
	float max_y;
	uint32_t state;
};

MeasuredStep measured_player_step;
MeasuredStep measured_option_steps[2];
PlayerShotMotion player_shot_motion[kPlayerShotCount];
PlayerDiagnostic player_diagnostic;

float saved_player_x;
float saved_player_y;
float saved_option_positions[2][2];
unsigned int saved_option_count;

struct ProjectedPlayerShot {
	uint8_t* slot;
	float original_x;
	float original_y;
};

ProjectedPlayerShot projected_player_shots[kPlayerShotCount];
unsigned int projected_player_shot_count;

struct LaserMotion {
	float last[kLaserFieldCount];
	float step[kLaserFieldCount];
	bool active_last;
};

struct ProjectedLaser {
	uint8_t* slot;
	float original[kLaserFieldCount];
};

LaserMotion laser_motion[kLaserSlotCount];
ProjectedLaser projected_lasers[kLaserSlotCount];
unsigned int projected_laser_count;
unsigned int laser_angle_jumps;

struct NativeFpsState {
	int32_t counter;
	int64_t window_start;
	float lost_fast;
	float lost_slow;
	char text[256];
};

struct Float3 {
	float x;
	float y;
	float z;
};

uint8_t* game_address(uintptr_t rva) {
	return (uint8_t*)(game_base + rva);
}

bool replay_is_active(const void* controller);
void draw_replay_slow_indicator();
void flush_hud_text_queue();

bool call_targets(uint8_t* site, uintptr_t target) {
	if (site[0] != 0xE8)
		return false;
	int32_t displacement = 0;
	memcpy(&displacement, site + 1, sizeof(displacement));
	return (uintptr_t)(site + 5) + displacement == target;
}

bool thprac_loaded() {
	if (thprac_module != nullptr)
		return true;
	thprac_module = ToolStateX64::Module();
	return thprac_module != nullptr;
}

bool thprac_owns_update_call() {
	return thprac_loaded() &&
		*(const uint8_t*)game_address(kGameUpdateCallRva) == 0xCC;
}

void mirror_focus_for_thprac() {
	if (!thprac_owns_update_call() || kThpracShiftHeldRva == 0)
		return;
	// twprac reads the raw Shift byte for its slowdown. Mirror the game's
	// Focus action into that byte so thprac follows the game key binding.
	*(uint8_t*)game_address(kThpracShiftHeldRva) =
		(physical_input_state & kInputFocusMask) != 0 ? 1 : 0;
}

bool game_window_is_foreground() {
	const HWND foreground = GetForegroundWindow();
	if (foreground == nullptr)
		return false;
	DWORD process_id = 0;
	GetWindowThreadProcessId(foreground, &process_id);
	return process_id == GetCurrentProcessId();
}

void update_foreground_state() {
	const bool foreground = game_window_is_foreground();
	if (game_foreground_known && foreground != game_foreground) {
		interpolation_presentation_owed = 0.0;
	}
	game_foreground = foreground;
	game_foreground_known = true;
}

bool module_rva_is_writable(HMODULE module, uintptr_t rva, size_t size) {
	if (module == nullptr || size == 0)
		return false;
	const uint8_t* base = (const uint8_t*)module;
	const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
	if (dos->e_magic != IMAGE_DOS_SIGNATURE)
		return false;
	const IMAGE_NT_HEADERS64* nt =
		(const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE ||
		nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
		return false;
	}
	if (rva + size < rva ||
		rva + size > nt->OptionalHeader.SizeOfImage) {
		return false;
	}
	const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
	for (unsigned int i = 0; i < nt->FileHeader.NumberOfSections;
		++i, ++section) {
		const uintptr_t start = section->VirtualAddress;
		const size_t section_size = section->Misc.VirtualSize != 0
			? section->Misc.VirtualSize
			: section->SizeOfRawData;
		if (!(section->Characteristics & IMAGE_SCN_MEM_WRITE))
			continue;
		if (rva >= start && rva + size <= start + section_size)
			return true;
	}
	return false;
}

void discover_thprac_interpolation_state() {
	if (thprac_interpolation_checked || !thprac_owns_update_call())
		return;
	thprac_interpolation_checked = true;

	wchar_t path[1024] = {};
	if (!GetModuleFileNameW(thprac_module, path, _countof(path))) {
		printf("TH06NC: thprac path unavailable, UI replay disabled\n");
		return;
	}
	char hash[65] = {};
	if (!sha256_file(path, hash)) {
		printf("TH06NC: thprac hash unavailable, UI replay disabled\n");
		return;
	}

	for (const ThpracInterpolationVersion& version :
		kThpracInterpolationVersions) {
		if (strcmp(hash, version.sha256) != 0)
			continue;
		if (!module_rva_is_writable(thprac_module,
				version.game_gui_progress_rva, sizeof(LONG))) {
			printf("TH06NC: thprac UI state is outside a writable image "
				"section, UI replay disabled\n");
			return;
		}
		ToolStateX64::UseState((volatile LONG*)(
			(uint8_t*)thprac_module + version.game_gui_progress_rva));
		printf("TH06NC: thprac %s UI replay state at RVA 0x%llX\n",
			hash, (unsigned long long)version.game_gui_progress_rva);
		return;
	}

	printf("TH06NC: unsupported thprac hash %s, searching UI state by behavior\n",
		hash);
}

void prepare_thprac_for_extra_presentation() {
	ToolStateX64::ReadyToDraw();
}

using CreateSwapChainForHwndFunction = HRESULT(__fastcall*)(
	IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
	const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*,
	IDXGIOutput*, IDXGISwapChain1**);
using CreateSwapChainFunction = HRESULT(__fastcall*)(
	DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
CreateSwapChainForHwndFunction create_swapchain_for_hwnd_original;
CreateSwapChainFunction create_swapchain_original;

void track_swapchain(IDXGISwapChain* swapchain) {
	if (swapchain != nullptr)
		d3d11_install_swapchain_present_hook(swapchain);
}

HRESULT __fastcall create_swapchain_for_hwnd_flip(
	IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
	const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output,
	IDXGISwapChain1** swapchain) {
	if (create_swapchain_for_hwnd_original == nullptr || desc == nullptr)
		return E_POINTER;
	d3d11_prepare_swapchain_recreate();
	if (fullscreen != nullptr && !fullscreen->Windowed) {
		swapchain_creation_path = 4;
		DXGI_SWAP_CHAIN_FULLSCREEN_DESC adjusted_fullscreen = {};
		const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* use_fullscreen =
			fullscreen;
		const UINT refresh = d3d11_fullscreen_refresh_override(
			desc->Width, desc->Height);
		if (refresh != 0) {
			adjusted_fullscreen = *fullscreen;
			adjusted_fullscreen.RefreshRate.Numerator = refresh;
			adjusted_fullscreen.RefreshRate.Denominator = 1;
			use_fullscreen = &adjusted_fullscreen;
		}
		HRESULT result = create_swapchain_for_hwnd_original(
			device, window, desc, use_fullscreen, output, swapchain);
		swapchain_creation_result = result;
		if (SUCCEEDED(result) && swapchain != nullptr &&
			!d3d11_validate_swapchain(*swapchain)) {
			if (*swapchain != nullptr) {
				(*swapchain)->Release();
				*swapchain = nullptr;
			}
			result = E_FAIL;
			swapchain_creation_result = result;
		}
		if (FAILED(result) && use_fullscreen != fullscreen) {
			result = create_swapchain_for_hwnd_original(
				device, window, desc, fullscreen, output, swapchain);
			swapchain_creation_result = result;
			if (SUCCEEDED(result) && swapchain != nullptr &&
				!d3d11_validate_swapchain(*swapchain)) {
				if (*swapchain != nullptr) {
					(*swapchain)->Release();
					*swapchain = nullptr;
				}
				result = E_FAIL;
				swapchain_creation_result = result;
			}
		}
		if (SUCCEEDED(result) && swapchain != nullptr)
			track_swapchain(*swapchain);
		return result;
	}
	DXGI_SWAP_CHAIN_DESC1 adjusted = *desc;
	d3d11_prepare_flip_discard(&adjusted, X64Config::AllowTearing != FALSE);
	swapchain_creation_path = 1;
	HRESULT result = create_swapchain_for_hwnd_original(
		device, window, &adjusted, fullscreen, output, swapchain);
	swapchain_creation_result = result;
	if (SUCCEEDED(result) && swapchain != nullptr &&
		!d3d11_validate_swapchain(*swapchain)) {
		if (*swapchain != nullptr) {
			(*swapchain)->Release();
			*swapchain = nullptr;
		}
		result = E_FAIL;
		swapchain_creation_result = result;
	}
	if (FAILED(result)) {
		printf("D3D11: FLIP_DISCARD+tearing creation failed (0x%08lx), "
			"retrying without tearing\n",
			(unsigned long)result);
		d3d11_prepare_flip_discard(&adjusted, false);
		result = create_swapchain_for_hwnd_original(
			device, window, &adjusted, fullscreen, output, swapchain);
		swapchain_creation_result = result;
		if (SUCCEEDED(result) && swapchain != nullptr &&
			!d3d11_validate_swapchain(*swapchain)) {
			if (*swapchain != nullptr) {
				(*swapchain)->Release();
				*swapchain = nullptr;
			}
			result = E_FAIL;
			swapchain_creation_result = result;
		}
		if (FAILED(result)) {
			printf("D3D11: FLIP_DISCARD creation failed (0x%08lx), "
				"retrying the game desc\n", (unsigned long)result);
			result = create_swapchain_for_hwnd_original(
				device, window, desc, fullscreen, output, swapchain);
			swapchain_creation_result = result;
			if (SUCCEEDED(result) && swapchain != nullptr &&
				!d3d11_validate_swapchain(*swapchain)) {
				if (*swapchain != nullptr) {
					(*swapchain)->Release();
					*swapchain = nullptr;
				}
				result = E_FAIL;
				swapchain_creation_result = result;
			}
		}
	}
	if (SUCCEEDED(result) && swapchain != nullptr)
		track_swapchain(*swapchain);
	return result;
}

HRESULT create_swapchain_for_hwnd_from_legacy(
	DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapchain,
	bool allow_tearing) {
	if (desc == nullptr || swapchain == nullptr)
		return E_POINTER;
	if (!desc->Windowed)
		return create_swapchain_original(desc, swapchain);
	IDXGIFactory* factory =
		*(IDXGIFactory* const*)game_address(kDxgiFactoryObjectRva);
	IUnknown* device =
		*(IUnknown* const*)game_address(kD3d11DeviceObjectRva);
	if (factory == nullptr || device == nullptr)
		return E_POINTER;

	IDXGIFactory2* factory2 = nullptr;
	HRESULT result = factory->QueryInterface(IID_PPV_ARGS(&factory2));
	if (FAILED(result))
		return result;

	DXGI_SWAP_CHAIN_DESC1 adjusted = {};
	adjusted.Width = desc->BufferDesc.Width;
	adjusted.Height = desc->BufferDesc.Height;
	adjusted.Format = desc->BufferDesc.Format;
	adjusted.Stereo = FALSE;
	adjusted.SampleDesc = desc->SampleDesc;
	adjusted.BufferUsage = desc->BufferUsage;
	adjusted.BufferCount = desc->BufferCount;
	adjusted.Flags = desc->Flags;
	d3d11_prepare_flip_discard(&adjusted, allow_tearing);

	DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen = {};
	fullscreen.RefreshRate = desc->BufferDesc.RefreshRate;
	fullscreen.ScanlineOrdering = desc->BufferDesc.ScanlineOrdering;
	fullscreen.Windowed = desc->Windowed;

	IDXGISwapChain1* created = nullptr;
	swapchain_creation_path = 2;
	result = factory2->CreateSwapChainForHwnd(
		device, desc->OutputWindow, &adjusted, &fullscreen, nullptr,
		&created);
	swapchain_creation_result = result;
	if (SUCCEEDED(result) && !d3d11_validate_swapchain(created)) {
		if (created != nullptr) {
			created->Release();
			created = nullptr;
		}
		result = E_FAIL;
		swapchain_creation_result = result;
	}
	if (SUCCEEDED(result))
		*swapchain = created;
	if (SUCCEEDED(result))
		track_swapchain(created);
	factory2->Release();
	return result;
}

HRESULT __fastcall create_swapchain_flip(
	DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapchain) {
	if (create_swapchain_original == nullptr || desc == nullptr)
		return E_POINTER;
	d3d11_prepare_swapchain_recreate();
	if (!desc->Windowed) {
		swapchain_creation_path = 4;
		DXGI_SWAP_CHAIN_DESC adjusted = *desc;
		DXGI_SWAP_CHAIN_DESC* use_desc = desc;
		const UINT refresh = d3d11_fullscreen_refresh_override(
			desc->BufferDesc.Width, desc->BufferDesc.Height);
		if (refresh != 0) {
			adjusted.BufferDesc.RefreshRate.Numerator = refresh;
			adjusted.BufferDesc.RefreshRate.Denominator = 1;
			use_desc = &adjusted;
		}
		HRESULT result = create_swapchain_original(use_desc, swapchain);
		swapchain_creation_result = result;
		if (SUCCEEDED(result) && swapchain != nullptr &&
			!d3d11_validate_swapchain(*swapchain)) {
			if (*swapchain != nullptr) {
				(*swapchain)->Release();
				*swapchain = nullptr;
			}
			result = E_FAIL;
			swapchain_creation_result = result;
		}
		if (FAILED(result) && use_desc != desc) {
			result = create_swapchain_original(desc, swapchain);
			swapchain_creation_result = result;
			if (SUCCEEDED(result) && swapchain != nullptr &&
				!d3d11_validate_swapchain(*swapchain)) {
				if (*swapchain != nullptr) {
					(*swapchain)->Release();
					*swapchain = nullptr;
				}
				result = E_FAIL;
				swapchain_creation_result = result;
			}
		}
		if (SUCCEEDED(result) && swapchain != nullptr)
			track_swapchain(*swapchain);
		return result;
	}
	if (kDxgiFactoryObjectRva != 0) {
		HRESULT result = create_swapchain_for_hwnd_from_legacy(
			desc, swapchain, X64Config::AllowTearing != FALSE);
		if (SUCCEEDED(result)) {
			if (swapchain != nullptr)
				track_swapchain(*swapchain);
			return result;
		}
		printf("D3D11: CreateSwapChainForHwnd+tearing failed "
			"(0x%08lx), retrying without tearing\n",
			(unsigned long)result);
		result = create_swapchain_for_hwnd_from_legacy(
			desc, swapchain, false);
		if (SUCCEEDED(result)) {
			if (swapchain != nullptr)
				track_swapchain(*swapchain);
			return result;
		}
		printf("D3D11: CreateSwapChainForHwnd failed (0x%08lx), "
			"falling back to the game swap chain\n",
			(unsigned long)result);
		swapchain_creation_path = 3;
		result = create_swapchain_original(desc, swapchain);
		swapchain_creation_result = result;
		if (SUCCEEDED(result) && swapchain != nullptr)
			track_swapchain(*swapchain);
		return result;
	}
	DXGI_SWAP_CHAIN_DESC adjusted = *desc;
	d3d11_prepare_flip_discard(&adjusted, X64Config::AllowTearing != FALSE);
	swapchain_creation_path = 3;
	HRESULT result = create_swapchain_original(&adjusted, swapchain);
	swapchain_creation_result = result;
	if (SUCCEEDED(result) && swapchain != nullptr)
		track_swapchain(*swapchain);
	if (FAILED(result)) {
		printf("D3D11: legacy FLIP_DISCARD+tearing creation failed "
			"(0x%08lx), retrying without tearing\n",
			(unsigned long)result);
		d3d11_prepare_flip_discard(&adjusted, false);
		result = create_swapchain_original(&adjusted, swapchain);
		swapchain_creation_result = result;
		if (SUCCEEDED(result) && swapchain != nullptr)
			track_swapchain(*swapchain);
		if (FAILED(result)) {
			printf("D3D11: legacy FLIP_DISCARD creation failed "
				"(0x%08lx), retrying the game desc\n",
				(unsigned long)result);
			result = create_swapchain_original(desc, swapchain);
			swapchain_creation_result = result;
			if (SUCCEEDED(result) && swapchain != nullptr)
				track_swapchain(*swapchain);
		}
	}
	return result;
}

double ticks_to_ms(uint64_t ticks) {
	return diag_frequency.QuadPart != 0
		? (double)ticks * 1000.0 / (double)diag_frequency.QuadPart
		: 0.0;
}

uint64_t hash_bytes(uint64_t hash, const void* data, size_t size) {
	const uint8_t* bytes = (const uint8_t*)data;
	while (size >= sizeof(uint64_t)) {
		uint64_t word = 0;
		memcpy(&word, bytes, sizeof(word));
		hash ^= word;
		hash *= 1099511628211ull;
		hash ^= hash >> 32;
		bytes += sizeof(word);
		size -= sizeof(word);
	}
	while (size-- != 0) {
		hash ^= *bytes++;
		hash *= 1099511628211ull;
	}
	return hash;
}

uint64_t hash_logic_state() {
	uint64_t hash = 1469598103934665603ull;
	for (const auto& region : kLogicStateRegions) {
		hash = hash_bytes(hash, game_address(region[0]), region[1]);
	}
	return hash;
}

bool ensure_logic_state_snapshot() {
	if (logic_state_snapshot != nullptr)
		return true;
	logic_state_snapshot = (uint8_t*)VirtualAlloc(nullptr, kLogicStateSize,
		MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	return logic_state_snapshot != nullptr;
}

void save_logic_state_snapshot() {
	size_t offset = 0;
	for (const auto& region : kLogicStateRegions) {
		memcpy(logic_state_snapshot + offset, game_address(region[0]),
			region[1]);
		offset += region[1];
	}
	logic_state_snapshot_hash = hash_bytes(1469598103934665603ull,
		logic_state_snapshot, kLogicStateSize);
}

void restore_logic_state_if_changed() {
	if (logic_state_snapshot == nullptr)
		return;
	const uint64_t current_hash = hash_logic_state();
	if (current_hash == logic_state_snapshot_hash)
		return;

	size_t offset = 0;
	for (const auto& region : kLogicStateRegions) {
		memcpy(game_address(region[0]), logic_state_snapshot + offset,
			region[1]);
		offset += region[1];
	}
	++current_frame_state_restores;
}

// The update at RVA 0x10870 scales the velocity by 1/2, 1/2.5 or
// 1/3 while a bullet is spawning, and by 1/2 while it is despawning.
float bullet_step_scale(uint16_t state) {
	switch (state) {
	case kBulletStateSpawningFast:
	case kBulletStateDespawning:
		return 0.5f;
	case kBulletStateSpawningNormal:
		return 0.4f;
	case kBulletStateSpawningSlow:
		return 1.0f / 3.0f;
	default:
		return 1.0f;
	}
}

void advance_bullets(float t) {
	projected_bullet_count = 0;
	for (unsigned int i = 0; i < kBulletSlotCount; ++i) {
		uint8_t* bullet =
			game_address(kBulletSlotsRva) + (size_t)i * kBulletSlotSize;
		const uint16_t state =
			*(const uint16_t*)(bullet + kBulletStateOffset);
		if (state == kBulletStateInactive) {
			continue;
		}

		ProjectedBullet& projected = projected_bullets[projected_bullet_count++];
		projected.slot = bullet;
		float* position = (float*)(bullet + kBulletPositionOffset);
		const float* velocity = (const float*)(bullet + kBulletVelocityOffset);
		const float scale = bullet_step_scale(state);
		memcpy(projected.original_position, position,
			sizeof(projected.original_position));
		for (unsigned int axis = 0; axis < 3; ++axis) {
			position[axis] = position[axis] +
				velocity[axis] * scale * t;
		}
	}
	current_frame_bullets_projected = projected_bullet_count;
}

void restore_flying_bullets() {
	for (unsigned int i = 0; i < projected_bullet_count; ++i) {
		const ProjectedBullet& projected = projected_bullets[i];
		memcpy(projected.slot + kBulletPositionOffset,
			projected.original_position,
			sizeof(projected.original_position));
	}
	projected_bullet_count = 0;
}

void read_laser_fields(const uint8_t* slot, float* values) {
	values[0] = *(const float*)(slot + kLaserPositionOffset);
	values[1] = *(const float*)(slot + kLaserPositionOffset + 4);
	values[2] = *(const float*)(slot + kLaserAngleOffset);
	values[3] = *(const float*)(slot + kLaserStartOffset);
	values[4] = *(const float*)(slot + kLaserEndOffset);
	values[5] = *(const float*)(slot + kLaserWidthOffset);
}

float wrap_angle_step(float step) {
	constexpr float two_pi = 6.2831853072f;
	constexpr float pi = 3.1415926536f;
	while (step > pi)
		step -= two_pi;
	while (step < -pi)
		step += two_pi;
	return step;
}

void reset_laser_measurements() {
	memset(laser_motion, 0, sizeof(laser_motion));
	laser_angle_jumps = 0;
}

void measure_lasers() {
	laser_angle_jumps = 0;
	for (unsigned int i = 0; i < kLaserSlotCount; ++i) {
		uint8_t* slot =
			game_address(kLaserSlotsRva) + (size_t)i * kLaserSlotSize;
		const bool active =
			*(const uint8_t*)(slot + kLaserActiveOffset) != 0;
		float values[kLaserFieldCount];
		read_laser_fields(slot, values);
		LaserMotion& motion = laser_motion[i];

		const float dx = values[0] - motion.last[0];
		const float dy = values[1] - motion.last[1];
		const float angle_step =
			wrap_angle_step(values[2] - motion.last[2]);
		const bool position_reused =
			dx * dx + dy * dy >= kLaserMaxStep * kLaserMaxStep;
		const bool angle_jump =
			angle_step >= kLaserMaxAngleStep ||
			angle_step <= -kLaserMaxAngleStep;
		const bool reused =
			motion.active_last && (position_reused || angle_jump);
		if (active && motion.active_last && angle_jump)
			++laser_angle_jumps;

		for (unsigned int field = 0; field < kLaserFieldCount; ++field) {
			motion.step[field] =
				active && motion.active_last && !reused
					? (field == 2
						? angle_step
						: values[field] - motion.last[field])
					: 0.0f;
			motion.last[field] = values[field];
		}
		motion.active_last = active;
	}
}

void advance_lasers(float t) {
	projected_laser_count = 0;
	for (unsigned int i = 0; i < kLaserSlotCount; ++i) {
		uint8_t* slot =
			game_address(kLaserSlotsRva) + (size_t)i * kLaserSlotSize;
		if (*(const uint8_t*)(slot + kLaserActiveOffset) == 0)
			continue;

		ProjectedLaser& projected =
			projected_lasers[projected_laser_count++];
		projected.slot = slot;
		float current[kLaserFieldCount];
		read_laser_fields(slot, current);
		for (unsigned int field = 0; field < kLaserFieldCount; ++field) {
			projected.original[field] = current[field];
			current[field] +=
				laser_motion[i].step[field] * t;
		}
		*(float*)(slot + kLaserPositionOffset) = current[0];
		*(float*)(slot + kLaserPositionOffset + 4) = current[1];
		*(float*)(slot + kLaserAngleOffset) = current[2];
		*(float*)(slot + kLaserStartOffset) = current[3];
		*(float*)(slot + kLaserEndOffset) = current[4];
		*(float*)(slot + kLaserWidthOffset) = current[5];
	}
	current_frame_lasers_projected = projected_laser_count;
}

void restore_lasers() {
	for (unsigned int i = 0; i < projected_laser_count; ++i) {
		const ProjectedLaser& projected = projected_lasers[i];
		uint8_t* slot = projected.slot;
		*(float*)(slot + kLaserPositionOffset) =
			projected.original[0];
		*(float*)(slot + kLaserPositionOffset + 4) =
			projected.original[1];
		*(float*)(slot + kLaserAngleOffset) =
			projected.original[2];
		*(float*)(slot + kLaserStartOffset) =
			projected.original[3];
		*(float*)(slot + kLaserEndOffset) =
			projected.original[4];
		*(float*)(slot + kLaserWidthOffset) =
			projected.original[5];
	}
	projected_laser_count = 0;
}

void measure_step(MeasuredStep* motion, const float* position,
	float max_step) {
	if (motion->known) {
		motion->step_x = position[0] - motion->last_x;
		motion->step_y = position[1] - motion->last_y;
		if (max_step > 0.0f &&
			motion->step_x * motion->step_x +
				motion->step_y * motion->step_y >=
			max_step * max_step) {
			motion->step_x = 0.0f;
			motion->step_y = 0.0f;
		}
	} else {
		motion->step_x = 0.0f;
		motion->step_y = 0.0f;
		motion->known = true;
	}
	motion->last_x = position[0];
	motion->last_y = position[1];
}

void reset_player_measurements() {
	memset(&measured_player_step, 0, sizeof(measured_player_step));
	memset(measured_option_steps, 0, sizeof(measured_option_steps));
	memset(player_shot_motion, 0, sizeof(player_shot_motion));
}

void measure_player_and_shots() {
	uint8_t* player = game_address(kPlayerStateRva);
	player_diagnostic.input =
		*(const uint32_t*)game_address(kInputStateRva);
	player_diagnostic.position_x =
		*(const float*)(player + kPlayerX);
	player_diagnostic.position_y =
		*(const float*)(player + kPlayerY);
	player_diagnostic.speed =
		*(const float*)(player + kPlayerSpeed);
	player_diagnostic.focus_speed =
		*(const float*)(player + kPlayerFocusSpeed);
	player_diagnostic.diagonal =
		*(const float*)(player + kPlayerDiagonal);
	player_diagnostic.focus_diagonal =
		*(const float*)(player + kPlayerFocusDiagonal);
	player_diagnostic.multiplier_x =
		*(const float*)(player + kPlayerMoveMultiplierX);
	player_diagnostic.multiplier_y =
		*(const float*)(player + kPlayerMoveMultiplierY);
	const float left =
		*(const float*)game_address(kPlayerLeftLevelRva);
	const float top =
		*(const float*)game_address(kPlayerTopLevelRva);
	player_diagnostic.min_x = left;
	player_diagnostic.max_x = left +
		*(const float*)game_address(kPlayerWidthLevelRva);
	player_diagnostic.min_y = top;
	player_diagnostic.max_y = top +
		*(const float*)game_address(kPlayerHeightLevelRva);
	player_diagnostic.state =
		*(const uint32_t*)(player + kPlayerStateOffset);
	measure_step(&measured_player_step, (float*)(player + kPlayerX),
		kPlayerMaxStep);
	player_diagnostic.measured_x = measured_player_step.step_x;
	player_diagnostic.measured_y = measured_player_step.step_y;
	for (unsigned int option = 0; option < 2; ++option) {
		float* option_position = (float*)(
			player + kPlayerOptionsOffset +
			option * kPlayerOptionSize);
		measure_step(&measured_option_steps[option], option_position,
			kPlayerMaxStep);
		player_diagnostic.option_x[option] = option_position[0];
		player_diagnostic.option_y[option] = option_position[1];
		player_diagnostic.option_step_x[option] =
			measured_option_steps[option].step_x;
		player_diagnostic.option_step_y[option] =
			measured_option_steps[option].step_y;
	}

	uint8_t* shots = player + kPlayerShotsOffset;
	for (unsigned int i = 0; i < kPlayerShotCount; ++i) {
		uint8_t* shot = shots + (size_t)i * kPlayerShotSize;
		PlayerShotMotion& motion = player_shot_motion[i];
		const uint16_t state = *(const uint16_t*)(
			shot + kPlayerShotStateOffset);
		if (state == 0) {
			motion.active_last = false;
			motion.step.known = false;
			motion.last_type = 0;
			continue;
		}

		float* position =
			(float*)(shot + kPlayerShotDrawPositionOffset);
		const float* logical = (const float*)(
			shot + kPlayerShotLogicalPositionOffset);
		const uint16_t type = *(const uint16_t*)(
			shot + kPlayerShotTypeOffset);
		const float logical_dx =
			logical[0] - motion.last_logical_x;
		const float logical_dy =
			logical[1] - motion.last_logical_y;
		const bool reused =
			motion.active_last && (
				type != motion.last_type ||
				logical_dx * logical_dx + logical_dy * logical_dy >=
					kPlayerShotMaxStep * kPlayerShotMaxStep);
		if (!motion.active_last || reused) {
			motion.step.last_x = position[0];
			motion.step.last_y = position[1];
			motion.step.step_x = 0.0f;
			motion.step.step_y = 0.0f;
			motion.step.known = true;
			motion.active_last = true;
		} else {
			measure_step(&motion.step, position, kPlayerShotMaxStep);
		}
		motion.last_logical_x = logical[0];
		motion.last_logical_y = logical[1];
		motion.last_type = type;
	}
}

bool player_body_prediction_allowed() {
	if (kGameModeRva == 0)
		return false;
	if (*(const uint32_t*)game_address(kGameModeRva) != kGameplayMode)
		return false;
	if (kGameUpdatesBlockedRva != 0 &&
		*(const uint8_t*)game_address(kGameUpdatesBlockedRva) >= 2)
		return false;
	if (kTimeStopRva != 0 &&
		*(const uint8_t*)game_address(kTimeStopRva) != 0)
		return false;
	if (kReplaySpeedBlockedRva != 0 &&
		*(const uint8_t*)game_address(kReplaySpeedBlockedRva) != 0)
		return false;
	if (kBulletUpdateBlockedRva != 0 &&
		*(const uint8_t*)game_address(kBulletUpdateBlockedRva) != 0)
		return false;
	return true;
}

// Replay records are 12-byte {frame, input, previous}; the manager's +0x30 field is
// the next frame to process. Use the record that covers it, not the live keyboard.
bool replay_next_input(uint32_t* input) {
	uint8_t* manager =
		*(uint8_t* const*)game_address(kReplayControllerRva);
	if (manager == nullptr)
		return false;
	uint32_t* record = *(uint32_t**)manager;
	if (record == nullptr)
		return false;
	const uint32_t frame =
		*(const uint32_t*)(manager + kReplayNextFrameOffset);
	while (frame >= record[3])
		record = (uint32_t*)((uint8_t*)record + kReplayRecordSize);
	*input = record[1] & kReplayInputMask;
	return true;
}

bool game_updates_blocked() {
	// v1.08 exposes a pause/menu state here. Do not reuse it as the
	// Replay-slow prerequisite: normal Replay may pass through nonzero
	// menu/transition values.
	if (kGameModeRva != 0 &&
		*(const uint32_t*)game_address(kGameModeRva) != kGameplayMode) {
		return true;
	}
	if (kGameUpdatesBlockedRva != 0 &&
		*(const uint8_t*)game_address(kGameUpdatesBlockedRva) >= 2) {
		return true;
	}
	if (kTimeStopRva != 0 &&
		*(const uint8_t*)game_address(kTimeStopRva) != 0) {
		return true;
	}
	if (kReplaySpeedBlockedRva != 0 &&
		*(const uint8_t*)game_address(kReplaySpeedBlockedRva) != 0) {
		return true;
	}
	return kBulletUpdateBlockedRva != 0 &&
		*(const uint8_t*)game_address(kBulletUpdateBlockedRva) != 0;
}

PlayerInterpolation::Step predicted_player_step() {
	PlayerInterpolation::Step step = { 0.0f, 0.0f };
	if (!player_body_prediction_allowed())
		return step;

	const void* replay_controller =
		*(void* const*)game_address(kReplayControllerRva);
	uint32_t input;
	if (replay_is_active(replay_controller)) {
		if (current_frame_updates != 1 || replay_slow_active ||
			!replay_next_input(&input))
			return step;
	} else {
		input = *(const uint32_t*)game_address(kInputStateRva);
	}
	const PlayerInterpolation::Controls controls =
		PlayerInterpolation::StandardControls(input, kInputFocusMask);
	uint8_t* player = game_address(kPlayerStateRva);
	step = PlayerInterpolation::FromSpeeds(controls.direction,
		controls.focus,
		*(const float*)(player + kPlayerSpeed),
		*(const float*)(player + kPlayerFocusSpeed),
		*(const float*)(player + kPlayerDiagonal),
		*(const float*)(player + kPlayerFocusDiagonal));
	step.x *= *(const float*)(player + kPlayerMoveMultiplierX);
	step.y *= *(const float*)(player + kPlayerMoveMultiplierY);

	const float min_x =
		*(const float*)game_address(kPlayerLeftLevelRva);
	const float min_y =
		*(const float*)game_address(kPlayerTopLevelRva);
	const float max_x = min_x +
		*(const float*)game_address(kPlayerWidthLevelRva);
	const float max_y = min_y +
		*(const float*)game_address(kPlayerHeightLevelRva);
	float clamp_min_x = min_x;
	float clamp_max_x = max_x;
	float clamp_min_y = min_y;
	float clamp_max_y = max_y;
	if (!isfinite(clamp_min_x) || !isfinite(clamp_max_x) ||
		!isfinite(clamp_min_y) || !isfinite(clamp_max_y) ||
		clamp_min_x >= clamp_max_x || clamp_min_y >= clamp_max_y) {
		clamp_min_x = 0.0f;
		clamp_max_x = 640.0f;
		clamp_min_y = 0.0f;
		clamp_max_y = 480.0f;
	}
	PlayerInterpolation::ClampStep(
		*(const float*)(player + kPlayerX),
		*(const float*)(player + kPlayerY),
		clamp_min_x, clamp_max_x, clamp_min_y, clamp_max_y, &step);
	return step;
}

void advance_player_and_options(float t) {
	if (game_updates_blocked()) {
		current_frame_player_projected = false;
		return;
	}
	uint8_t* player = game_address(kPlayerStateRva);
	float* position = (float*)(player + kPlayerX);
	const PlayerInterpolation::Step predicted = predicted_player_step();
	const float extra_x =
		(predicted.x - measured_player_step.step_x) * t;
	const float extra_y =
		(predicted.y - measured_player_step.step_y) * t;

	saved_player_x = position[0];
	saved_player_y = position[1];
	position[0] += predicted.x * t;
	position[1] += predicted.y * t;

	saved_option_count = 0;
	for (unsigned int option = 0; option < 2; ++option) {
		float* option_position = (float*)(
			player + kPlayerOptionsOffset +
			option * kPlayerOptionSize);
		saved_option_positions[option][0] = option_position[0];
		saved_option_positions[option][1] = option_position[1];
		option_position[0] +=
			measured_option_steps[option].step_x * t + extra_x;
		option_position[1] +=
			measured_option_steps[option].step_y * t + extra_y;
		++saved_option_count;
	}
	current_frame_player_projected = true;
}

void restore_player_and_options() {
	uint8_t* player = game_address(kPlayerStateRva);
	float* position = (float*)(player + kPlayerX);
	position[0] = saved_player_x;
	position[1] = saved_player_y;
	for (unsigned int option = 0; option < saved_option_count; ++option) {
		float* option_position = (float*)(
			player + kPlayerOptionsOffset +
			option * kPlayerOptionSize);
		option_position[0] = saved_option_positions[option][0];
		option_position[1] = saved_option_positions[option][1];
	}
	saved_option_count = 0;
}

void advance_player_shots(float t) {
	projected_player_shot_count = 0;
	uint8_t* player = game_address(kPlayerStateRva);
	uint8_t* shots = player + kPlayerShotsOffset;
	for (unsigned int i = 0; i < kPlayerShotCount; ++i) {
		uint8_t* shot = shots + (size_t)i * kPlayerShotSize;
		if (*(const uint16_t*)(shot + kPlayerShotStateOffset) == 0)
			continue;
		const MeasuredStep& motion = player_shot_motion[i].step;
		if (!motion.known)
			continue;

		ProjectedPlayerShot& projected =
			projected_player_shots[projected_player_shot_count++];
		float* position =
			(float*)(shot + kPlayerShotDrawPositionOffset);
		projected.slot = shot;
		projected.original_x = position[0];
		projected.original_y = position[1];
		position[0] += motion.step_x * t;
		position[1] += motion.step_y * t;
	}
	current_frame_player_shots_projected =
		projected_player_shot_count;
}

void restore_player_shots() {
	for (unsigned int i = 0; i < projected_player_shot_count; ++i) {
		const ProjectedPlayerShot& projected =
			projected_player_shots[i];
		float* position = (float*)(
			projected.slot + kPlayerShotDrawPositionOffset);
		position[0] = projected.original_x;
		position[1] = projected.original_y;
	}
	projected_player_shot_count = 0;
}

void save_native_fps_state(NativeFpsState* state) {
	if (kNativeFpsCounterRva == 0 || kNativeFpsWindowStartRva == 0 ||
		kNativeFpsLostFastRva == 0 || kNativeFpsLostSlowRva == 0 ||
		kNativeFpsTextRva == 0) {
		return;
	}
	state->counter =
		*(const int32_t*)game_address(kNativeFpsCounterRva);
	state->window_start =
		*(const int64_t*)game_address(kNativeFpsWindowStartRva);
	state->lost_fast =
		*(const float*)game_address(kNativeFpsLostFastRva);
	state->lost_slow =
		*(const float*)game_address(kNativeFpsLostSlowRva);
	memcpy(state->text, game_address(kNativeFpsTextRva),
		sizeof(state->text));
}

void restore_native_fps_state(const NativeFpsState* state) {
	if (kNativeFpsCounterRva == 0 || kNativeFpsWindowStartRva == 0 ||
		kNativeFpsLostFastRva == 0 || kNativeFpsLostSlowRva == 0 ||
		kNativeFpsTextRva == 0) {
		return;
	}
	*(int32_t*)game_address(kNativeFpsCounterRva) = state->counter;
	*(int64_t*)game_address(kNativeFpsWindowStartRva) =
		state->window_start;
	*(float*)game_address(kNativeFpsLostFastRva) = state->lost_fast;
	*(float*)game_address(kNativeFpsLostSlowRva) = state->lost_slow;
	memcpy(game_address(kNativeFpsTextRva), state->text,
		sizeof(state->text));
}

const char* game_mode_name(uint32_t mode) {
	switch (mode) {
	case kMenuMode:
		return "menu";
	case kGameplayMode:
		return "gameplay";
	default:
		return "other";
	}
}

bool replay_is_active(const void* controller) {
	return controller != nullptr &&
		*(const uint8_t*)((const uint8_t*)controller +
			kReplayActiveOffset) != 0;
}

void select_simulation_state() {
	if (game_version != X64Game::Th06ncV108) {
		kTimeStopRva = 0;
		return;
	}
	bool old_simulation = false;
	if (kReplayVersionRva != 0 && kReplayControllerRva != 0) {
		const void* controller =
			*(void* const*)game_address(kReplayControllerRva);
		if (replay_is_active(controller)) {
			const uint16_t version =
				*(const uint16_t*)game_address(kReplayVersionRva);
			old_simulation = version > 0 && version <= 0x10F;
		}
	}
	kBulletSlotsRva = old_simulation ? 0x59F198 : 0x48F628;
	kLaserSlotsRva = old_simulation ? 0x6941A8 : 0x584638;
	kPlayerStateRva = old_simulation ? 0x6A4330 : 0x594840;
	kTimeStopRva = old_simulation ? 0x59EEB9 : 0x48F349;
}

char* allocate_near_game(size_t size) {
	const uintptr_t offsets[] = {
		0x10000000, 0x20000000, 0x30000000, 0x40000000,
	};
	for (uintptr_t offset : offsets) {
		const uintptr_t hint = (game_base + offset) & ~(uintptr_t)0xFFFF;
		void* memory = VirtualAlloc((void*)hint, size,
			MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
		if (memory == nullptr)
			continue;
		const intptr_t delta = (intptr_t)memory -
			(intptr_t)(game_address(kReplayRateTextPatchRva) + 7);
		if (delta >= INT32_MIN && delta <= INT32_MAX)
			return (char*)memory;
		VirtualFree(memory, 0, MEM_RELEASE);
	}
	return nullptr;
}

uint8_t* allocate_near_game_executable(uintptr_t target, size_t size) {
	const uintptr_t offsets[] = {
		0x10000000, 0x20000000, 0x30000000, 0x40000000,
	};
	const uintptr_t absolute_target = game_base + target;
	for (uintptr_t offset : offsets) {
		const uintptr_t hint = (game_base + offset) & ~(uintptr_t)0xFFFF;
		void* memory = VirtualAlloc((void*)hint, size,
			MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
		if (memory == nullptr)
			continue;
		const intptr_t delta =
			(intptr_t)memory - (intptr_t)absolute_target;
		if (delta >= INT32_MIN && delta <= INT32_MAX)
			return (uint8_t*)memory;
		VirtualFree(memory, 0, MEM_RELEASE);
	}
	return nullptr;
}

bool install_replay_rate_text_patch() {
	uint8_t* site = game_address(kReplayRateTextPatchRva);
	static const uint8_t expected[] = { 0x48, 0x8D, 0x1D };
	if (memcmp(site, expected, sizeof(expected)) != 0)
		return false;
	memcpy(&replay_rate_text_original_displacement, site + 3,
		sizeof(replay_rate_text_original_displacement));
	replay_rate_text = allocate_near_game(0x1000);
	if (replay_rate_text == nullptr)
		return false;
	sprintf_s(replay_rate_text, 16, "x%u", X64Config::ReplayFastRate);
	const int32_t displacement = (int32_t)(
		(intptr_t)replay_rate_text -
		(intptr_t)(site + 7));
	patch_bytes(site + 3, (void*)&displacement, sizeof(displacement));
	replay_rate_text_patch_installed = true;
	return true;
}

bool install_replay_slow_native_branch() {
	if (kReplayRateBranchRva == 0 || kReplayRateColorRva == 0 ||
		kReplayRateGlyphRva == 0 || kReplayRateDotsRva == 0)
		return false;
	static const uint8_t expected_branch[] = {
		0x0F, 0x84, 0xE9, 0x01, 0x00, 0x00,
	};
	static const uint8_t expected_color[] = {
		0x80, 0xFF, 0xFF, 0x00,
	};
	static const uint8_t expected_glyph[] = {
		0xB0, 0x78,
	};
	static const uint8_t expected_dots[] = {
		0xF3, 0x0F, 0x10, 0x45, 0xEC,
	};
	if (memcmp(game_address(kReplayRateBranchRva),
			expected_branch, sizeof(expected_branch)) != 0 ||
		memcmp(game_address(kReplayRateColorRva),
			expected_color, sizeof(expected_color)) != 0 ||
		memcmp(game_address(kReplayRateGlyphRva),
			expected_glyph, sizeof(expected_glyph)) != 0 ||
		memcmp(game_address(kReplayRateDotsRva),
			expected_dots, sizeof(expected_dots)) != 0) {
		return false;
	}
	replay_slow_native_ready = true;
	return true;
}

void restore_replay_rate_text() {
	if (!replay_rate_text_patch_installed)
		return;
	patch_bytes(game_address(kReplayRateTextPatchRva) + 3,
		(void*)&replay_rate_text_original_displacement,
		sizeof(replay_rate_text_original_displacement));
	replay_rate_text_patch_installed = false;
}

using ReplayIndicatorFunction =
	int64_t(__fastcall*)(void*, void*, void*);
ReplayIndicatorFunction replay_indicator_original;
using HudTextFlushFunction =
	int64_t(__fastcall*)(void*, void*, void*);

using UpdateChainFunction = int64_t(__fastcall*)(void*);
UpdateChainFunction logic_update_original;

using InputUpdateFunction = uint32_t(__fastcall*)();
InputUpdateFunction input_update_original;
using InputUpdateFunction107b = int64_t(__fastcall*)(void*);
InputUpdateFunction107b input_update_original_107b;

uint32_t __fastcall input_update_hook() {
	live_input_state = input_update_original();
#ifdef OILP_UI_TEXT_EDITOR
	if (EditorInput::Blocked()) {
		live_input_state = 0;
		physical_input_state = 0;
		*(uint32_t*)game_address(kInputStateRva) = 0;
	}
#endif
	physical_input_state = live_input_state;
	mirror_focus_for_thprac();
	return live_input_state;
}

int64_t __fastcall input_update_hook_107b(void* input) {
	const int64_t result = input_update_original_107b(input);
	live_input_state = *(const uint32_t*)game_address(kInputStateRva);
#ifdef OILP_UI_TEXT_EDITOR
	if (EditorInput::Blocked()) {
		live_input_state = 0;
		physical_input_state = 0;
		*(uint32_t*)game_address(kInputStateRva) = 0;
	}
#endif
	return result;
}

using InputTaskFunction = int64_t(__fastcall*)(void*);
InputTaskFunction input_task_original;

int64_t __fastcall input_task_hook(void* task) {
	const int64_t result = input_task_original(task);
	physical_input_state = *(const uint32_t*)game_address(kInputStateRva);
#ifdef OILP_UI_TEXT_EDITOR
	if (EditorInput::Blocked()) {
		physical_input_state = 0;
		*(uint32_t*)game_address(kInputStateRva) = 0;
	}
#endif
	mirror_focus_for_thprac();
	return result;
}

void apply_replay_fast_rate(UINT rate) {
	const uint8_t* compare = game_address(kReplayFastLoopCompareRva);
	uint8_t* branch = game_address(kReplayFastLoopBranchRva);
	if (rate < 2)
		rate = 2;
	else if (rate > 64)
		rate = 64;
	X64Config::ReplayFastRate = rate;
	if (replay_rate_text_patch_installed && replay_rate_text != nullptr)
		sprintf_s(replay_rate_text, 16, "x%u", rate);
	if (!replay_fast_rate_hook_installed)
		return;
	patch_bytes(branch, replay_fast_branch_original,
		sizeof(replay_fast_branch_original));
	const uint8_t extra_updates = (uint8_t)(rate - 1);
	replay_fast_rate_applied = extra_updates;
	patch_bytes((void*)(compare + 2), (void*)&extra_updates,
		sizeof(extra_updates));
}

bool install_replay_fast_rate_patch() {
	uint8_t* compare = game_address(kReplayFastLoopCompareRva);
	uint8_t* branch = game_address(kReplayFastLoopBranchRva);
	if (kReplayFastCompareSize == 0 || kReplayFastBranchSize == 0 ||
		memcmp(compare, kReplayFastCompareExpected,
			kReplayFastCompareSize) != 0 ||
		memcmp(branch, kReplayFastBranchExpected,
			kReplayFastBranchSize) != 0) {
		return false;
	}
	memcpy(replay_fast_branch_original, branch,
		kReplayFastBranchSize);
	replay_fast_rate_hook_installed = true;
	apply_replay_fast_rate(X64Config::ReplayFastRate);
	return true;
}

int64_t __fastcall replay_indicator_hook(
	void* controller, void* render, void* extra) {
	if (replay_indicator_original == nullptr)
		return 0;
	if (thprac_loaded())
		return replay_indicator_original(controller, render, extra);
	if (game_version == X64Game::Th06ncV108 &&
		replay_slow_active && replay_slow_native_ready &&
		replay_rate_text_patch_installed &&
		replay_rate_text != nullptr) {
		static const uint8_t branch_nops[] = {
			0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
		};
		static const uint8_t expected_branch[] = {
			0x0F, 0x84, 0xE9, 0x01, 0x00, 0x00,
		};
		static const uint8_t white[] = {
			0xFF, 0xFF, 0xFF, 0x00,
		};
		static const uint8_t yellow[] = {
			0x80, 0xFF, 0xFF, 0x00,
		};
		static const uint8_t glyph_slash[] = {
			0xB0, 0x2F,
		};
		static const uint8_t glyph_x[] = {
			0xB0, 0x78,
		};
		uint8_t* branch = game_address(kReplayRateBranchRva);
		uint8_t* color = game_address(kReplayRateColorRva);
		uint8_t* glyph = game_address(kReplayRateGlyphRva);
		uint8_t* dots = game_address(kReplayRateDotsRva);
		uint8_t dots_jump[5] = { 0xE9 };
		const int32_t dots_displacement = (int32_t)(
			(intptr_t)game_address(kReplayRateDotsTargetRva) -
			(intptr_t)(dots + 5));
		memcpy(dots_jump + 1, &dots_displacement,
			sizeof(dots_displacement));
		patch_bytes(branch, (void*)branch_nops, sizeof(branch_nops));
		patch_bytes(color, (void*)white, sizeof(white));
		patch_bytes(glyph, (void*)glyph_slash, sizeof(glyph_slash));
		static const uint8_t expected_dots[] = {
			0xF3, 0x0F, 0x10, 0x45, 0xEC,
		};
		patch_bytes(dots, (void*)dots_jump, sizeof(dots_jump));
		sprintf_s(replay_rate_text, 16, "/%u",
			X64Config::ReplaySlowDiv);
		++native_slow_draw_calls;
		const int64_t result =
			replay_indicator_original(controller, render, extra);
		patch_bytes(branch, (void*)expected_branch,
			sizeof(expected_branch));
		patch_bytes(color, (void*)yellow, sizeof(yellow));
		patch_bytes(glyph, (void*)glyph_x, sizeof(glyph_x));
		patch_bytes(dots, (void*)expected_dots,
			sizeof(expected_dots));
		sprintf_s(replay_rate_text, 16, "x%u",
			X64Config::ReplayFastRate);
		return result;
	}
	if (replay_rate_text_patch_installed && replay_rate_text != nullptr) {
		sprintf_s(replay_rate_text, 16, "x%u",
			X64Config::ReplayFastRate);
	}
	const int64_t result =
		replay_indicator_original(controller, render, extra);
	if (replay_slow_active && !replay_slow_native_ready) {
		draw_replay_slow_indicator();
		flush_hud_text_queue();
	}
	return result;
}

int64_t __fastcall hud_text_flush_hook(
	void* manager, void* arg2, void* arg3) {
	const int64_t result =
		((HudTextFlushFunction)game_address(kHudTextFlushRva))(
		manager, arg2, arg3);
	if (replay_slow_active && !replay_slow_native_ready) {
		draw_replay_slow_indicator();
		flush_hud_text_queue();
	}
	return result;
}

void align_bgm_after_replay_slow() {
	if (kAudioStreamRva == 0 || kAudioPositionRva == 0 ||
		kAudioLengthRva == 0 || kAudioSeekRva == 0 ||
		kAudioLoopPointsRva == 0) {
		return;
	}
	const int stream = *(int*)game_address(kAudioStreamRva);
	if (stream < 0 || replay_slow_frames <= 0)
		return;

	using AudioPositionFunction = int64_t(__fastcall*)(int);
	using AudioLengthFunction = int64_t(__fastcall*)(int);
	using AudioSeekFunction = int64_t(__fastcall*)(int64_t, int);
	const int64_t position =
		((AudioPositionFunction)game_address(kAudioPositionRva))(stream);
	if (position < 0)
		return;

	int64_t target = replay_slow_bgm_start >= 0
		? replay_slow_bgm_start +
			replay_slow_frames * kAudioBytesPerGameFrame
		: position - (int64_t)(
			replay_slow_debt * kAudioBytesPerGameFrame + 0.5);
	const bool looping =
		*(uint8_t*)game_address(kAudioLoopFlagRva) != 0;
	const bool use_loop_points =
		*(uint8_t*)game_address(kAudioLoopPointsFlagRva) != 0;
	const int64_t loop_start =
		*(int64_t*)game_address(kAudioLoopPointsRva);
	const int64_t loop_end =
		*(int64_t*)(game_address(kAudioLoopPointsRva) +
			sizeof(int64_t));
	if (target < 0)
		target = 0;
	if (looping && use_loop_points && loop_end > loop_start) {
		const int64_t loop_length = loop_end - loop_start;
		while (target >= loop_end)
			target -= loop_length;
	} else {
		const int64_t length =
			((AudioLengthFunction)game_address(kAudioLengthRva))(stream);
		if (length > 0 && target >= length)
			return;
	}
	replay_last_bgm_position = position;
	replay_last_bgm_target = target;
	((AudioSeekFunction)game_address(kAudioSeekRva))(target, stream);
}

bool replay_slow_prerequisites() {
	if (!Config::ReplaySpeedControl ||
		*(uint32_t*)game_address(kGameModeRva) != kGameplayMode) {
		return false;
	}
	bool in_replay = kReplayModeRva != 0 &&
		*(uint8_t*)game_address(kReplayModeRva) != 0;
	if (!in_replay && kReplayControllerRva != 0) {
		const void* controller =
			*(void* const*)game_address(kReplayControllerRva);
		in_replay = replay_is_active(controller);
	}
	if (!in_replay)
		return false;
	if (kReplaySpeedBlockedRva != 0 &&
		*(uint8_t*)game_address(kReplaySpeedBlockedRva) != 0) {
		return false;
	}
	return true;
}

bool replay_slow_requested() {
	if (!replay_slow_prerequisites())
		return false;
	uint32_t input = physical_input_state | live_input_state;
	// v1.08 keeps the physical action mask in this global during replay. Older
	// builds replace it with the recorded replay input, which must not trigger
	// slowdown on its own.
	if (game_version == X64Game::Th06ncV108 && kInputStateRva != 0)
		input |= *(const uint32_t*)game_address(kInputStateRva);
	return (input & kInputFocusMask) != 0;
}

bool thprac_replay_slow_requested() {
	if (!replay_slow_prerequisites())
		return false;
	if (kThpracShiftHeldRva == 0 && kThpracFarTriggerHeldRva == 0)
		return false;
	const bool shift_held =
		kThpracShiftHeldRva != 0 &&
		*(const uint8_t*)game_address(kThpracShiftHeldRva) != 0;
	const bool trigger_held =
		kThpracFarTriggerHeldRva != 0 &&
		*(const uint8_t*)game_address(kThpracFarTriggerHeldRva) != 0;
	return shift_held || trigger_held;
}

void begin_replay_slow() {
	using AudioPositionFunction = int64_t(__fastcall*)(int);
	const int stream = kAudioStreamRva != 0
		? *(int*)game_address(kAudioStreamRva) : -1;
	replay_slow_stream = stream;
	replay_slow_bgm_start = stream >= 0 && kAudioPositionRva != 0
		? ((AudioPositionFunction)game_address(kAudioPositionRva))(stream)
		: -1;
	replay_slow_frames = 0;
	replay_slow_ticks = 0;
	replay_slow_credit = 0.0;
	replay_slow_debt = 0.0;
	replay_slow_active = true;
	replay_last_bgm_position = -1;
	replay_last_bgm_target = -1;
}

void end_replay_slow() {
	align_bgm_after_replay_slow();
	replay_slow_active = false;
	replay_slow_stream = -1;
	replay_slow_bgm_start = -1;
	replay_slow_frames = 0;
	replay_slow_ticks = 0;
	replay_slow_credit = 0.0;
	replay_slow_debt = 0.0;
}

int64_t __fastcall update_chain_hook(void* chain) {
	auto update_chain =
		(UpdateChainFunction)game_address(kUpdateChainRva);

	if (!replay_slow_requested()) {
		if (replay_slow_active)
			end_replay_slow();
		replay_slow_credit = 0.0;
		logic_update_ran = true;
		return update_chain(chain);
	}

	bool run_update = false;
	if (!replay_slow_active) {
		begin_replay_slow();
		run_update = true;
	} else {
		const int stream = kAudioStreamRva != 0
			? *(int*)game_address(kAudioStreamRva) : -1;
		if (stream != replay_slow_stream) {
			begin_replay_slow();
			run_update = true;
		} else {
			replay_slow_credit += 1.0 / (double)X64Config::ReplaySlowDiv;
			if (replay_slow_credit >= 1.0 - 1e-9) {
				replay_slow_credit -= 1.0;
				run_update = true;
			}
		}
	}

	logic_update_ran = run_update;
	if (!run_update)
		return 0;
	if (!logic_update_hook_installed) {
		++replay_slow_frames;
		replay_slow_debt = (double)replay_slow_frames *
			((double)X64Config::ReplaySlowDiv - 1.0);
	}
	return update_chain(chain);
}

int64_t __fastcall replay_fast_update_hook(void* chain) {
	if (replay_slow_active)
		return 0;
	return ((UpdateChainFunction)game_address(kUpdateChainRva))(chain);
}

void update_thprac_slow_tracking() {
	if (!thprac_owns_update_call()) {
		return;
	}
	const bool requested = thprac_replay_slow_requested();
	if (requested && !replay_slow_active)
		begin_replay_slow();
	else if (!requested && replay_slow_active)
		end_replay_slow();
}

int64_t __fastcall update_chain_entry_hook(void* chain) {
	update_thprac_slow_tracking();
	++logic_updates_this_frame;
	++total_logic_updates;
	if (extra_render_active || extra_presentation_active)
		++extra_logic_updates;
	logic_update_ran = true;
	if (replay_slow_active)
		++replay_slow_frames;
	return logic_update_original(chain);
}

bool install_logic_update_hook() {
	if (logic_update_hook_installed)
		return true;
	static const uint8_t expected_prologue_107[] = {
		0x48, 0x89, 0x5C, 0x24, 0x08,
		0x48, 0x89, 0x6C, 0x24, 0x10,
		0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
	};
	static const uint8_t expected_prologue_108[] = {
		0x48, 0x89, 0x5C, 0x24, 0x10,
		0x48, 0x89, 0x6C, 0x24, 0x18,
		0x56, 0x57, 0x41, 0x54, 0x41, 0x56,
	};
	const uint8_t* expected_prologue =
		game_version == X64Game::Th06ncV108
			? expected_prologue_108 : expected_prologue_107;
	const size_t expected_size =
		game_version == X64Game::Th06ncV108
			? sizeof(expected_prologue_108)
			: sizeof(expected_prologue_107);
	uint8_t* target = game_address(kUpdateChainRva);
	if (memcmp(target, expected_prologue, expected_size) != 0)
		return false;
	logic_update_original = (UpdateChainFunction)install_x64_detour(
		target, (void*)&update_chain_entry_hook, expected_size);
	logic_update_hook_installed = logic_update_original != nullptr;
	return logic_update_hook_installed;
}

void restore_thprac_replay_defaults() {
	uint8_t* compare = game_address(kReplayFastLoopCompareRva);
	uint8_t* branch = game_address(kReplayFastLoopBranchRva);
	bool compare_matches = kReplayFastCompareSize >= 3;
	if (compare_matches) {
		for (uint8_t i = 0; i < kReplayFastCompareSize; ++i) {
			const uint8_t expected = i == 2
				? replay_fast_rate_applied
				: kReplayFastCompareExpected[i];
			if (compare[i] != expected) {
				compare_matches = false;
				break;
			}
		}
	}
	if (compare_matches) {
		const uint8_t default_extra_updates = 7;
		patch_bytes(game_address(kReplayFastLoopImmediateRva),
			(void*)&default_extra_updates, sizeof(default_extra_updates));
		replay_fast_rate_applied = default_extra_updates;
	}
	bool branch_matches = kReplayFastBranchSize >= 2 &&
		branch[0] == 0xEB && branch[1] == kReplayFastBranchOffset;
	if (branch_matches) {
		const uint8_t normal_branch = 0x74;
		patch_bytes(branch, (void*)&normal_branch, sizeof(normal_branch));
	}
}

void synchronize_thprac_compatibility() {
	if (!thprac_loaded() || thprac_compatibility_ready)
		return;
	restore_replay_rate_text();
	if (replay_fast_rate_hook_installed) {
		restore_thprac_replay_defaults();
		replay_fast_rate_hook_installed = false;
	}
	const bool logic_hook = install_logic_update_hook();
	thprac_compatibility_ready = true;
	printf("TH06NC: thprac compatibility active, logic update hook %d\n",
		logic_hook ? 1 : 0);
}

UINT thprac_external_game_fps() {
	if (!thprac_loaded() || kFpsLimiterConstantRva == 0)
		return 0;
	const uint64_t period =
		*(const uint64_t*)game_address(kFpsLimiterConstantRva);
	if (period == 0)
		return 0;
	LARGE_INTEGER frequency;
	if (!QueryPerformanceFrequency(&frequency) ||
		frequency.QuadPart <= 0) {
		return 0;
	}
	const uint64_t fps =
		((uint64_t)frequency.QuadPart + period / 2) / period;
	return fps > 0 && fps <= 1000 ? (UINT)fps : 0;
}

double interpolation_present_rate() {
	double rate = 0.0;
	if (X64Config::InterpolationFPS != 0) {
		rate = (double)X64Config::InterpolationFPS;
	} else {
		if (Limiter::game_fps <= 0.0)
			return 0.0;
		if (X64Config::Interpolation == 1) {
			rate = (double)Limiter::DisplayRefresh();
		} else {
			int multiplier = X64Config::Interpolation;
			if (multiplier < 0) {
				const UINT display = Limiter::DisplayRefresh();
				const UINT logic = (UINT)(Limiter::game_fps + 0.5);
				if (display == 0 || logic == 0)
					return 0.0;
				multiplier = (int)(display / logic);
			}
			if (multiplier < 2)
				return 0.0;
			rate = Limiter::game_fps * (double)multiplier;
		}
	}
	return rate;
}

bool interpolation_eligible() {
	if (!frame_compose_hook_installed ||
		(X64Config::Interpolation == 0 &&
			X64Config::InterpolationFPS == 0)) {
		return false;
	}
	const double rate = interpolation_present_rate();
	// A fixed presentation rate may run above the display refresh. It only stops when the
	// game's logic has caught up with the requested rate, or when the game is presenting
	// several logic updates in one frame (replay fast-forward and the like).
	if (rate <= Limiter::game_fps || current_frame_updates > 1) {
		return false;
	}
	return true;
}

unsigned int next_extra_presentations(LARGE_INTEGER& spacing) {
	InterpolationDiag::BeginFrame();
	spacing.QuadPart = 0;
	const double rate = interpolation_present_rate();
	if (!interpolation_eligible() || rate <= Limiter::game_fps) {
		interpolation_presentation_owed = 0.0;
		return 0;
	}

	if (rate != interpolation_last_rate ||
		Limiter::game_fps != interpolation_last_game_fps) {
		interpolation_presentation_owed = 0.0;
		interpolation_last_rate = rate;
		interpolation_last_game_fps = Limiter::game_fps;
	}

	interpolation_presentation_owed +=
		rate / Limiter::game_fps - 1.0;
	unsigned int extras = 0;
	while (interpolation_presentation_owed >= 1.0 - 1e-9 &&
		extras < kMaxExtraPresentations) {
		interpolation_presentation_owed -= 1.0;
		++extras;
	}
	if (interpolation_presentation_owed < 0.0)
		interpolation_presentation_owed = 0.0;
	else if (extras == kMaxExtraPresentations &&
		interpolation_presentation_owed >= 1.0) {
		interpolation_presentation_owed = 0.0;
	}
	if (extras == 0)
		return 0;

	spacing.QuadPart = Limiter::FrameWait().QuadPart /
		(LONGLONG)(extras + 1);
	return spacing.QuadPart > 0 ? extras : 0;
}

void write_diagnostic() {
	wchar_t path[1024] = {};
	if (!GetModuleFileNameW(nullptr, path, _countof(path)))
		return;
	wchar_t* slash = wcsrchr(path, L'\\');
	if (slash == nullptr)
		return;
	slash[1] = L'\0';
	wcscat_s(path, L"oilp_diag.txt");

	FILE* file = nullptr;
	if (_wfopen_s(&file, path, L"w") != 0 || file == nullptr)
		return;

	const unsigned int count = diag_frame_count < kDiagFrameCapacity
		? (unsigned int)diag_frame_count
		: kDiagFrameCapacity;
	const unsigned int start = diag_frame_count < kDiagFrameCapacity
		? 0
		: (unsigned int)(diag_frame_count % kDiagFrameCapacity);
	const uint8_t* player = game_address(kPlayerStateRva);
	const uint32_t game_mode =
		*(const uint32_t*)game_address(kGameModeRva);
	const uint32_t input =
		*(const uint32_t*)game_address(kInputStateRva);
	const void* replay_controller =
		*(void* const*)game_address(kReplayControllerRva);
	auto byte_at = [](uintptr_t rva) {
		return rva != 0
			? *(const uint8_t*)game_address(rva) : (uint8_t)0;
	};

	fprintf(file, "oilp x64 runtime diagnostics\n");
	fprintf(file, "version: %ls, module base 0x%p, process %lu\n",
		game_name(game_version), (void*)game_base,
		(unsigned long)GetCurrentProcessId());
	fprintf(file,
		"logic frame rate %.2f, display refresh %uHz\n",
		Limiter::game_fps, Limiter::DisplayRefresh());
	fprintf(file,
		"config: GameFPS %u, ReplaySpeedControl %d, "
		"ReplaySlowDiv %u, ReplayFastRate %u, "
		"ShowOverlay %d, DebugConsole %d, "
		"ForceFlipDiscard %d, interpolation mode %d, "
		"fixed rate %u, BulletsAndLasers %d, PlayerBody %d, "
		"PlayerShots %d, AllowTearing %d, FullscreenRefreshRate %d\n",
		Config::GameFPS, Config::ReplaySpeedControl ? 1 : 0,
		X64Config::ReplaySlowDiv, X64Config::ReplayFastRate,
		Config::ShowOverlay,
		Config::DebugConsole ? 1 : 0,
		X64Config::ForceFlipDiscard ? 1 : 0,
		X64Config::Interpolation, X64Config::InterpolationFPS,
		X64Config::InterpolateBulletsAndLasers ? 1 : 0,
		X64Config::InterpolatePlayerBody ? 1 : 0,
		X64Config::InterpolatePlayerShots ? 1 : 0,
		X64Config::AllowTearing ? 1 : 0,
		(int)Config::FullscreenRefreshRate);
	fprintf(file,
		"swap chain: FLIP_DISCARD hook %d, current FLIP_DISCARD %d, "
		"windowed %d, current tearing %d\n",
		flip_discard_hook_installed ? 1 : 0,
		d3d11_swapchain_is_flip_discard() ? 1 : 0,
		d3d11_swapchain_is_windowed() ? 1 : 0,
		d3d11_swapchain_allows_tearing() ? 1 : 0);
	fprintf(file,
		"swap chain creation: path %u, last result 0x%08lX\n",
		swapchain_creation_path, (unsigned long)swapchain_creation_result);
	d3d11_write_diagnostics(file);
	const int* screen_region = (const int*)game_address(kScreenRegionRva);
	fprintf(file, "game screen region: %d,%d - %d,%d\n",
		screen_region[0], screen_region[1], screen_region[2],
		screen_region[3]);
	fprintf(file,
		"hooks: replay indicator %d, update chain %d, "
		"replay fast call %d, HUD text flush %d, transition gate %d, "
		"input update %d, input task %d, replay fast rate %d, "
		"logic update %d, "
		"frame compose %d\n",
		replay_indicator_hook_installed ? 1 : 0,
		update_chain_hook_installed ? 1 : 0,
		replay_fast_call_hook_installed ? 1 : 0,
		hud_text_flush_hook_installed ? 1 : 0,
		transition_gate_installed ? 1 : 0,
		input_update_hook_installed ? 1 : 0,
		input_task_hook_installed ? 1 : 0,
		replay_fast_rate_hook_installed ? 1 : 0,
		logic_update_hook_installed ? 1 : 0,
		frame_compose_hook_installed ? 1 : 0);
	fprintf(file, "practice tool module: %d\n",
		practice_tool_loaded ? 1 : 0);
	fprintf(file,
		"thprac module: %d, compatibility %d, external FPS %u, "
		"replay fast x%u, UI replay %d\n",
		thprac_loaded() ? 1 : 0, thprac_compatibility_ready ? 1 : 0,
		thprac_external_game_fps(),
		(unsigned int)*(const uint8_t*)game_address(
			kReplayFastLoopImmediateRva) + 1,
		ToolStateX64::HasState() ? 1 : 0);
	fprintf(file,
		"game state: mode %u (%s), input 0x%08lx, "
		"live input 0x%08lX, focus %d, shoot %d, "
		"physical input 0x%08lX, physical focus %d, "
		"shift %d, trigger %d, "
		"replay controller 0x%p, replay active %d, slow active %d, "
		"slow updates %lld, BGM debt %.2f frame(s), "
		"replay blocked %d, game updates blocked %d, "
		"pause/menu state 0x%02X, time-stop %d, "
		"enemy updates blocked %d\n",
		game_mode, game_mode_name(game_mode), (unsigned long)input,
		(unsigned long)live_input_state,
		(live_input_state & kInputFocusMask) != 0 ? 1 : 0,
		(live_input_state & kInputShootMask) != 0 ? 1 : 0,
		(unsigned long)physical_input_state,
		(physical_input_state & kInputFocusMask) != 0 ? 1 : 0,
		byte_at(kThpracShiftHeldRva), byte_at(kThpracFarTriggerHeldRva),
		replay_controller, replay_is_active(replay_controller) ? 1 : 0,
		replay_slow_active ? 1 : 0,
		(long long)replay_slow_frames, replay_slow_debt,
		byte_at(kReplaySpeedBlockedRva),
		game_updates_blocked() ? 1 : 0,
		byte_at(kGameUpdatesBlockedRva),
		byte_at(kTimeStopRva),
		byte_at(kBulletUpdateBlockedRva));
	fprintf(file, "last slow BGM seek: %lld -> %lld\n",
		(long long)replay_last_bgm_position,
		(long long)replay_last_bgm_target);
	const uint16_t replay_version = kReplayVersionRva != 0
		? *(const uint16_t*)game_address(kReplayVersionRva) : 0;
	fprintf(file, "replay version: 0x%04X (%s)\n",
		replay_version,
		replay_version > 0 && replay_version <= 0x10F
			? "old simulation" : "current simulation");
	fprintf(file, "slow text: native %u, text draws %u, "
		"queue %u -> %u\n",
		native_slow_draw_calls, slow_text_draw_calls,
		slow_text_queue_before, slow_text_queue_after);
	fprintf(file, "last update ran: %d\n",
		logic_update_ran ? 1 : 0);
	LARGE_INTEGER logic_now;
	QueryPerformanceCounter(&logic_now);
	const double logic_seconds = logic_measure_start.QuadPart != 0
		? (double)(logic_now.QuadPart - logic_measure_start.QuadPart) /
			(double)diag_frequency.QuadPart
		: 0.0;
	uint64_t recorded_updates = 0;
	int64_t recorded_first_present = 0;
	int64_t recorded_last_present = 0;
	for (unsigned int i = 0; i < count; ++i) {
		const DiagFrame& frame =
			diag_frames[(start + i) % kDiagFrameCapacity];
		recorded_updates += frame.updates;
		if (i == 0)
			recorded_first_present = frame.present.QuadPart;
		recorded_last_present = frame.present.QuadPart;
	}
	const double recorded_seconds =
		(double)(recorded_last_present - recorded_first_present) /
		(double)diag_frequency.QuadPart;
	const double recorded_logic_fps = recorded_seconds > 0.0
		? (double)recorded_updates / recorded_seconds
		: 0.0;
	fprintf(file,
		"logic updates: total %llu, session %.3f fps, "
		"recorded window %.3f fps with %llu updates, "
		"during extra render/compose %llu\n",
		(unsigned long long)total_logic_updates,
		logic_seconds > 0.0
			? (double)total_logic_updates / logic_seconds
			: 0.0,
		recorded_logic_fps,
		(unsigned long long)recorded_updates,
		(unsigned long long)extra_logic_updates);
	char native_fps_text[257] = {};
	memcpy(native_fps_text, game_address(kNativeFpsTextRva),
		sizeof(native_fps_text) - 1);
	fprintf(file,
		"native FPS display: text \"%s\", counter %d, "
		"window start %lld\n",
		native_fps_text,
		*(const int32_t*)game_address(kNativeFpsCounterRva),
		(long long)*(const int64_t*)game_address(
			kNativeFpsWindowStartRva));
	fprintf(file,
		"interpolation: running %d, rate %.3f, extras total %llu, "
		"state snapshot %d, owed %.3f, window foreground %d\n",
		interpolation_eligible() ? 1 : 0,
		interpolation_present_rate(),
		(unsigned long long)interpolation_extra_count,
		logic_state_snapshot != nullptr ? 1 : 0,
		interpolation_presentation_owed,
		game_foreground ? 1 : 0);
	fprintf(file, "player: position %.3f,%.3f\n",
		*(const float*)(player + kPlayerX),
		*(const float*)(player + kPlayerY));
	const PlayerInterpolation::Step predicted =
		predicted_player_step();
	fprintf(file,
		"player prediction: state %u, input 0x%08lx, "
		"measured %.4f,%.4f, predicted %.4f,%.4f, "
		"speed %.4f/%.4f diagonal %.4f/%.4f multiplier %.4f/%.4f, "
		"bounds x %.3f..%.3f y %.3f..%.3f\n",
		player_diagnostic.state,
		(unsigned long)player_diagnostic.input,
		player_diagnostic.measured_x,
		player_diagnostic.measured_y,
		predicted.x, predicted.y,
		player_diagnostic.speed,
		player_diagnostic.focus_speed,
		player_diagnostic.diagonal,
		player_diagnostic.focus_diagonal,
		player_diagnostic.multiplier_x,
		player_diagnostic.multiplier_y,
		player_diagnostic.min_x,
		player_diagnostic.max_x,
		player_diagnostic.min_y,
		player_diagnostic.max_y);
	for (unsigned int option = 0; option < 2; ++option) {
		fprintf(file,
			"player option %u: position %.3f,%.3f, "
			"measured %.4f,%.4f\n",
			option,
			player_diagnostic.option_x[option],
			player_diagnostic.option_y[option],
			player_diagnostic.option_step_x[option],
			player_diagnostic.option_step_y[option]);
	}
	fprintf(file,
		"interpolated objects: enemy bullets %u, lasers %u, "
		"player %d, player shots %u, laser angle jumps %u\n",
		current_frame_bullets_projected,
		current_frame_lasers_projected,
		current_frame_player_projected ? 1 : 0,
		current_frame_player_shots_projected,
		laser_angle_jumps);
	const uint8_t* shots = player + kPlayerShotsOffset;
	for (unsigned int i = 0; i < kPlayerShotCount; ++i) {
		const uint8_t* shot =
			shots + (size_t)i * kPlayerShotSize;
		const uint16_t state = *(const uint16_t*)(
			shot + kPlayerShotStateOffset);
		if (state == 0)
			continue;
		const uint16_t type = *(const uint16_t*)(
			shot + kPlayerShotTypeOffset);
		const float* draw = (const float*)(
			shot + kPlayerShotDrawPositionOffset);
		const float* logical = (const float*)(
			shot + kPlayerShotLogicalPositionOffset);
		const MeasuredStep& motion = player_shot_motion[i].step;
		fprintf(file,
			"player shot %u: state %u, type %u, draw %.3f,%.3f, "
			"logical %.3f,%.3f, step %.4f,%.4f\n",
			i, state, type, draw[0], draw[1],
			logical[0], logical[1],
			motion.step_x, motion.step_y);
	}
	for (unsigned int i = 0; i < kLaserSlotCount; ++i) {
		const uint8_t* slot =
			game_address(kLaserSlotsRva) +
			(size_t)i * kLaserSlotSize;
		if (*(const uint8_t*)(slot + kLaserActiveOffset) == 0)
			continue;
		float values[kLaserFieldCount];
		read_laser_fields(slot, values);
		const LaserMotion& motion = laser_motion[i];
		fprintf(file,
			"laser %u: state %u, sprite %u, "
			"pos %.3f,%.3f, angle %.4f, start %.3f, end %.3f, "
			"width %.3f, step %.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n",
			i,
			(unsigned int)*(const uint8_t*)(slot + kLaserStateOffset),
			(unsigned int)*(const uint16_t*)(slot + kLaserSpriteOffset),
			values[0], values[1], values[2],
			values[3], values[4], values[5],
			motion.step[0], motion.step[1], motion.step[2],
			motion.step[3], motion.step[4], motion.step[5]);
	}
	fprintf(file, "frame work %.3fms, frame wait %.3fms\n",
		ticks_to_ms((uint64_t)Limiter::FrameWork().QuadPart),
		ticks_to_ms((uint64_t)Limiter::FrameWait().QuadPart));
	fprintf(file, "frames recorded: %llu, showing %u\n",
		(unsigned long long)diag_frame_count, count);

	for (unsigned int i = 0; i < count; ++i) {
		const DiagFrame& frame =
			diag_frames[(start + i) % kDiagFrameCapacity];
		fprintf(file,
			"frame %4u: mode %u, updates %u, update ran %d, "
			"slow %d, extras %u/%u, bullets %u, lasers %u, shots %u, "
			"player %d, restores %u, "
			"present %.3fms\n",
			i, frame.game_mode, frame.updates,
			frame.update_ran ? 1 : 0, frame.replay_slow ? 1 : 0,
			frame.extras_presented,
			frame.extras_requested, frame.bullets_projected,
			frame.lasers_projected,
			frame.player_shots_projected,
			frame.player_projected ? 1 : 0,
			frame.state_restores,
			ticks_to_ms((uint64_t)frame.present.QuadPart));
	}
	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

void check_diagnostic_hotkey() {
	const bool down = game_foreground && X64Imgui::HotkeyDown(Config::DiagKey);
	if (down && !diag_key_down)
		write_diagnostic();
	diag_key_down = down;
}

void draw_replay_slow_indicator() {
	if (!replay_slow_active || thprac_owns_update_call())
		return;
	if (kAsciiManagerRva == 0 || kDrawAsciiTextRva == 0)
		return;
	// th06nc's native replay indicator enters its gold fast-forward branch only
	// while the shoot bit is held. Draw the slow readout separately, as a white
	// "/N" in the same place thprac puts it.
	uint8_t* ascii = game_address(kAsciiManagerRva);
	if (ascii == nullptr)
		return;
	const uint32_t saved_color =
		*(uint32_t*)(ascii + kAsciiColorOffset);
	++slow_text_draw_calls;
	slow_text_queue_before =
		*(const uint32_t*)(ascii + kAsciiQueueCountOffset);
	*(uint32_t*)(ascii + kAsciiColorOffset) = 0xFFFFFFFFu;
	Float3 position = kInlineRenderChain ||
		game_version == X64Game::Th06ncV108
		? Float3{ 300.0f, 444.0f, 0.0f }
		: Float3{ 305.0f, 439.0f, 0.0f };
	((void(__fastcall*)(void*, Float3*, const char*, ...))
		game_address(kDrawAsciiTextRva))(ascii, &position, "/%u",
			X64Config::ReplaySlowDiv);
	slow_text_queue_after =
		*(const uint32_t*)(ascii + kAsciiQueueCountOffset);
	*(uint32_t*)(ascii + kAsciiColorOffset) = saved_color;
}

void flush_hud_text_queue() {
	if (kHudTextFlushRva == 0 || kAsciiManagerRva == 0)
		return;
	((HudTextFlushFunction)game_address(kHudTextFlushRva))(
		game_address(kAsciiManagerRva), nullptr, nullptr);
}

void render_chain_1_07b() {
	using RenderSetupFunction = void(__fastcall*)();
	using SupervisorUpdateFunction = void(__fastcall*)(void*, float, float);
	using GetDrawRectFunction = void(__fastcall*)(
		uint32_t*, uint32_t*, uint32_t*, uint32_t*);
	using SetDrawColorFunction = void(__fastcall*)(
		uint32_t, uint32_t, uint32_t, uint32_t);
	using SetDrawScreenFunction = void(__fastcall*)(int);
	using RenderTaskFunction = int64_t(__fastcall*)(void*);
	using FlushTextFunction = int64_t(__fastcall*)(
		void*, int, unsigned int, int, int);
	using RemoveTaskFunction = void(__fastcall*)(void*, void*);

	render_chain_transitioned = false;
	((RenderSetupFunction)game_address(0x19D0))();
	// The original call sets xmm1 = 0.0f and xmm2 = 1.0f.
	((SupervisorUpdateFunction)game_address(0x7CCB0))(
		game_address(0xC6DB90), 0.0f, 1.0f);
	uint32_t v17 = 0;
	uint32_t v16 = 0;
	uint32_t v15 = 0;
	uint32_t v14 = 0;
	((GetDrawRectFunction)game_address(0x855F0))(
		&v17, &v16, &v15, &v14);
	const uint32_t color = *(const uint32_t*)game_address(0x5547F0);
	((SetDrawColorFunction)game_address(0x97160))(
		(color >> 16) & 0xFF, (color >> 8) & 0xFF,
		color & 0xFF, (color >> 24) & 0xFF);
	((SetDrawScreenFunction)game_address(0x81330))(0);
	((SetDrawColorFunction)game_address(0x97160))(v17, v16, v15, v14);

	const RenderTaskFunction hud_task =
		(RenderTaskFunction)game_address(0x3E600);
	uint8_t* task = game_address(0x53C050);
	while (task != nullptr) {
		RenderTaskFunction callback =
			*(RenderTaskFunction*)(task + 0x08);
		uint8_t* next = *(uint8_t**)(task + 0x28);
		if (callback != nullptr) {
			int64_t result = 0;
			do {
				result = callback(*(void**)(task + 0x38));
			} while (result == 2);
			if (callback == hud_task)
				draw_replay_slow_indicator();

			uint8_t* anm = *(uint8_t**)game_address(0xABAC30);
			if (anm != nullptr) {
				const int count = *(const int*)(anm + 0x37064);
				if (count > 0) {
					((FlushTextFunction)game_address(0x83EB0))(
						anm + 0x27104, count, 4,
						*(const int*)(anm + 0x37068), 1);
					*(int*)(anm + 0x37064) = 0;
				}
			}

			if (result == 0) {
				((RemoveTaskFunction)game_address(0x12E10))(
					nullptr, task);
			} else if (result >= 3 && result <= 5) {
				((RenderSetupFunction)game_address(0x1C70))();
				if (anm != nullptr)
					*(int*)(anm + 0x20F80) = -1;
				render_chain_transitioned = true;
				return;
			}
		}
		task = next;
	}

	((RenderSetupFunction)game_address(0x1C70))();
	uint8_t* anm = *(uint8_t**)game_address(0xABAC30);
	if (anm != nullptr)
		*(int*)(anm + 0x20F80) = -1;
}

void render_chain() {
	if (kInlineRenderChain)
		render_chain_1_07b();
	else {
		if (kHudTextFlushCallRva == 0)
			draw_replay_slow_indicator();
		((void (*)())game_address(kRenderChainRva))();
	}
}

bool install_transition_gate_107a() {
	constexpr uintptr_t kBranchRva = 0x3C047;
	constexpr uintptr_t kContinueRva = 0x3C056;
	constexpr uintptr_t kTransitionRva = 0x3C05F;
	constexpr size_t kCaveSize = 38;
	static const uint8_t expected[] = {
		0x83, 0xE8, 0x03, 0x74, 0x13,
	};
	uint8_t* branch = game_address(kBranchRva);
	if (memcmp(branch, expected, sizeof(expected)) != 0)
		return false;

	uint8_t* cave = allocate_near_game_executable(
		kBranchRva, kCaveSize);
	if (cave == nullptr)
		return false;

	uint8_t code[kCaveSize] = {};
	size_t p = 0;
	auto emit = [&](uint8_t value) {
		code[p++] = value;
	};
	auto emit_jump = [&](uintptr_t target) {
		code[p++] = 0xE9;
		const int32_t displacement = (int32_t)(
			(intptr_t)target - (intptr_t)(cave + p + 4));
		memcpy(code + p, &displacement, sizeof(displacement));
		p += 4;
	};

	emit(0x83); emit(0xF8); emit(0x03);
	emit(0x74); emit(0x0F);
	emit(0x83); emit(0xF8); emit(0x04);
	emit(0x74); emit(0x0A);
	emit(0x83); emit(0xF8); emit(0x05);
	emit(0x74); emit(0x05);
	emit_jump((uintptr_t)game_address(kContinueRva));

	const uintptr_t flag = (uintptr_t)&render_chain_transitioned;
	emit(0x48); emit(0xB8);
	memcpy(code + p, &flag, sizeof(flag));
	p += sizeof(flag);
	emit(0xC6); emit(0x00); emit(0x01);
	emit_jump((uintptr_t)game_address(kTransitionRva));
	if (p != kCaveSize)
		return false;

	memcpy(cave, code, sizeof(code));
	FlushInstructionCache(GetCurrentProcess(), cave, sizeof(code));

	uint8_t patch[5] = { 0xE9 };
	const int32_t displacement = (int32_t)(
		(intptr_t)cave - (intptr_t)(branch + 5));
	memcpy(patch + 1, &displacement, sizeof(displacement));
	patch_bytes(branch, patch, sizeof(patch));
	return true;
}

bool install_transition_gate_108() {
	constexpr uintptr_t kBranchRva = 0x26A87;
	constexpr uintptr_t kContinueRva = 0x26A96;
	constexpr uintptr_t kTransitionRva = 0x26AA3;
	constexpr size_t kStolenBytes = 15;
	constexpr size_t kCaveSize = 64;
	uint8_t* branch = game_address(kBranchRva);
	static const uint8_t expected[] = {
		0x83, 0xEB, 0x03, 0x74, 0x00,
		0x83, 0xEB, 0x01, 0x74, 0x00,
		0x83, 0xFB, 0x01, 0x74, 0x00,
	};
	for (size_t i = 0; i < kStolenBytes; ++i) {
		if (expected[i] != 0 && branch[i] != expected[i])
			return false;
	}
	auto branch_target = [&](size_t offset) {
		int8_t displacement = 0;
		memcpy(&displacement, branch + offset + 1,
			sizeof(displacement));
		return branch + offset + 2 + displacement;
	};
	const uint8_t* transition = game_address(kTransitionRva);
	if (branch_target(3) != transition ||
		branch_target(8) != transition ||
		branch_target(13) != transition) {
		return false;
	}

	uint8_t* cave = allocate_near_game_executable(
		kBranchRva, kCaveSize);
	if (cave == nullptr)
		return false;

	uint8_t code[kCaveSize] = {};
	size_t p = 0;
	auto emit = [&](uint8_t value) {
		code[p++] = value;
	};
	auto emit_jump = [&](const uint8_t* target) {
		code[p++] = 0xE9;
		const int32_t displacement = (int32_t)(
			(intptr_t)target - (intptr_t)(cave + p + 4));
		memcpy(code + p, &displacement, sizeof(displacement));
		p += 4;
	};

	// Recreate the original 3/4/5 early-exit sequence. The only
	// difference is that the transition path marks the extra-frame gate
	// before joining the game's existing cleanup path.
	emit(0x83); emit(0xEB); emit(0x03); // sub ebx, 3
	emit(0x74); emit(0x0F);             // jz transition
	emit(0x83); emit(0xEB); emit(0x01); // sub ebx, 1
	emit(0x74); emit(0x0A);             // jz transition
	emit(0x83); emit(0xFB); emit(0x01); // cmp ebx, 1
	emit(0x74); emit(0x05);             // jz transition
	emit_jump(game_address(kContinueRva));
	emit(0x50);                         // push rax
	emit(0x48); emit(0xB8);             // mov rax, imm64
	const uintptr_t flag =
		(uintptr_t)&render_chain_transitioned;
	memcpy(code + p, &flag, sizeof(flag));
	p += sizeof(flag);
	emit(0xC6); emit(0x00); emit(0x01); // mov byte [rax], 1
	emit(0x58);                         // pop rax
	emit_jump(game_address(kTransitionRva));
	if (p > kCaveSize)
		return false;

	memcpy(cave, code, p);
	FlushInstructionCache(GetCurrentProcess(), cave, p);

	uint8_t patch[kStolenBytes] = {};
	patch[0] = 0xE9;
	const int32_t displacement = (int32_t)(
		(intptr_t)cave - (intptr_t)(branch + 5));
	memcpy(patch + 1, &displacement, sizeof(displacement));
	for (size_t i = 5; i < kStolenBytes; ++i)
		patch[i] = 0x90;
	patch_bytes(branch, patch, sizeof(patch));
	FlushInstructionCache(GetCurrentProcess(), branch, sizeof(patch));
	return true;
}

uintptr_t screen_flip() {
	return ((uintptr_t (*)())game_address(kScreenFlipRva))();
}

uintptr_t frame_begin() {
	render_chain_transitioned = false;
	select_simulation_state();
	synchronize_thprac_compatibility();
	update_thprac_slow_tracking();
	discover_thprac_interpolation_state();
	ToolStateX64::BeginFrame(thprac_owns_update_call());
	update_foreground_state();
	if (logic_update_hook_installed) {
		current_frame_updates =
			(uint32_t)(logic_updates_this_frame > 0xFFFFFFFFull
				? 0xFFFFFFFFull : logic_updates_this_frame);
		logic_update_ran = logic_updates_this_frame != 0;
		logic_updates_this_frame = 0;
	} else {
		current_frame_updates = logic_update_ran ? 1 : 0;
	}
	if (replay_slow_active) {
		++replay_slow_ticks;
		if (replay_slow_ticks > replay_slow_frames) {
			replay_slow_debt =
				(double)(replay_slow_ticks - replay_slow_frames);
		}
	}
	current_frame_extras_requested = 0;
	current_frame_extras_presented = 0;
	current_frame_bullets_projected = 0;
	current_frame_lasers_projected = 0;
	current_frame_player_shots_projected = 0;
	current_frame_player_projected = false;
	current_frame_state_restores = 0;
	Limiter::Tick();
	if (current_frame_updates == 1)
		measure_player_and_shots();
	else
		reset_player_measurements();
	if (current_frame_updates == 1)
		measure_lasers();
	else
		reset_laser_measurements();
	render_chain();
	return 0;
}

uintptr_t frame_finish() {
	if (extra_presentation_active) {
		const uintptr_t result = screen_flip();
		++current_frame_extras_presented;
		return result;
	}

	QueryPerformanceCounter(&normal_presentation_base);
	const uintptr_t result = screen_flip();
	ToolStateX64::EndFrame(thprac_owns_update_call());
	Limiter::MarkFrameWorkEnd();
	DiagFrame& frame =
		diag_frames[(size_t)(diag_frame_count % kDiagFrameCapacity)];
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	if (diag_start.QuadPart == 0)
		diag_start = now;
	frame.present.QuadPart = now.QuadPart - diag_start.QuadPart;
	frame.game_mode = *(uint32_t*)game_address(kGameModeRva);
	frame.updates = current_frame_updates;
	frame.extras_requested = 0;
	frame.extras_presented = 0;
	frame.bullets_projected = 0;
	frame.lasers_projected = 0;
	frame.player_shots_projected = 0;
	frame.state_restores = 0;
	frame.player_projected = false;
	frame.update_ran = logic_update_ran;
	frame.replay_slow = replay_slow_active;
	++diag_frame_count;
	check_diagnostic_hotkey();
	return result;
}

uintptr_t __fastcall frame_compose_hook() {
	if (frame_compose_original == nullptr)
		return 0;
	LARGE_INTEGER normal_end;
	const uintptr_t result = frame_compose_original();
	QueryPerformanceCounter(&normal_end);
	if (render_chain_transitioned)
		return result;

	LARGE_INTEGER spacing;
	const uint32_t extras = next_extra_presentations(spacing);
	current_frame_extras_requested = extras;
	if (extras == 0)
		return result;
	if (!ensure_logic_state_snapshot()) {
		current_frame_extras_requested = 0;
		printf("TH06NC: logic-state snapshot allocation failed\n");
		return result;
	}
	save_logic_state_snapshot();

	const LARGE_INTEGER frame_start = Limiter::FrameStart();
	const LARGE_INTEGER frame_wait = Limiter::FrameWait();
	const LARGE_INTEGER base = normal_presentation_base.QuadPart != 0
		? normal_presentation_base
		: normal_end;
	LARGE_INTEGER game_work;
	game_work.QuadPart = frame_start.QuadPart != 0
		? base.QuadPart - frame_start.QuadPart
		: 0;
	LARGE_INTEGER deadline;
	deadline.QuadPart = frame_start.QuadPart + frame_wait.QuadPart;
	const bool has_deadline =
		frame_start.QuadPart != 0 && game_work.QuadPart > 0;

	for (uint32_t k = 1; k <= extras; ++k) {
		LARGE_INTEGER target;
		target.QuadPart = base.QuadPart +
			spacing.QuadPart * (LONGLONG)k;
		if (has_deadline &&
			target.QuadPart + game_work.QuadPart > deadline.QuadPart) {
			continue;
		}

		Limiter::WaitUntil(target);
		const float t = (float)k / (float)(extras + 1);
		const bool updates_blocked = game_updates_blocked();
		if (X64Config::InterpolateBulletsAndLasers && !updates_blocked)
			advance_bullets(t);
		if (X64Config::InterpolatePlayerBody)
			advance_player_and_options(t);
		if (X64Config::InterpolatePlayerShots && !updates_blocked)
			advance_player_shots(t);
		if (X64Config::InterpolateBulletsAndLasers && !updates_blocked)
			advance_lasers(t);
		InterpolationDiag::Report(
			X64Config::InterpolatePlayerBody && current_frame_player_projected ? 1u : 0u,
			X64Config::InterpolatePlayerBody && current_frame_player_projected &&
				*(const uint8_t*)(game_address(kPlayerStateRva) + kPlayerOptionsVisible) != 0 &&
				(*(const uint8_t*)(game_address(kPlayerStateRva) + kPlayerStateOffset) == 0 ||
				 *(const uint8_t*)(game_address(kPlayerStateRva) + kPlayerStateOffset) == 3)
				? 2u
				: 0u,
			X64Config::InterpolatePlayerShots ? current_frame_player_shots_projected : 0u,
			X64Config::InterpolateBulletsAndLasers && !updates_blocked
				? current_frame_bullets_projected
				: 0u,
			X64Config::InterpolateBulletsAndLasers && !updates_blocked
				? current_frame_lasers_projected
				: 0u);
		extra_render_active = true;
		render_chain();
		extra_render_active = false;
		if (X64Config::InterpolateBulletsAndLasers)
			restore_lasers();
		if (X64Config::InterpolatePlayerShots)
			restore_player_shots();
		if (X64Config::InterpolatePlayerBody)
			restore_player_and_options();
		restore_flying_bullets();
		prepare_thprac_for_extra_presentation();

		NativeFpsState native_fps;
		save_native_fps_state(&native_fps);
		extra_presentation_active = true;
		frame_compose_original();
		extra_presentation_active = false;
		restore_native_fps_state(&native_fps);
		restore_logic_state_if_changed();
		++interpolation_extra_count;
	}

	if (diag_frame_count != 0) {
		DiagFrame& frame = diag_frames[
			(size_t)((diag_frame_count - 1) % kDiagFrameCapacity)];
		frame.extras_requested = current_frame_extras_requested;
		frame.extras_presented = current_frame_extras_presented;
		frame.bullets_projected = current_frame_bullets_projected;
		frame.lasers_projected = current_frame_lasers_projected;
		frame.player_shots_projected =
			current_frame_player_shots_projected;
		frame.player_projected = current_frame_player_projected;
		frame.state_restores = current_frame_state_restores;
	}
	return result;
}
}

void th06nc_install_patches() {
	if (installed)
		return;
	installed = true;
	game_base = (uintptr_t)GetModuleHandleW(nullptr);
	if (game_base == 0) {
		printf("TH06NC: game module is unavailable\n");
		return;
	}
	practice_tool_loaded =
		GetModuleHandleW(L"th06nc_test.dll") != nullptr;
	Limiter::external_game_fps = thprac_external_game_fps;
	QueryPerformanceFrequency(&diag_frequency);
	QueryPerformanceCounter(&logic_measure_start);
	const bool thprac_present = thprac_loaded();
	discover_thprac_interpolation_state();

	if (kInputUpdateIsDetour) {
		static const uint8_t expected_prologue[] = {
			0x40, 0x57, 0x48, 0x81, 0xEC, 0xC0, 0x00, 0x00,
			0x00, 0x48, 0x8B, 0xF9, 0x8B, 0x49, 0x20,
		};
		uint8_t* input_update = game_address(kInputUpdateRva);
		if (memcmp(input_update, expected_prologue,
				sizeof(expected_prologue)) == 0) {
			input_update_original_107b =
				(InputUpdateFunction107b)install_x64_detour(
					input_update, (void*)&input_update_hook_107b,
					sizeof(expected_prologue));
			input_update_hook_installed =
				input_update_original_107b != nullptr;
		}
		if (!input_update_hook_installed) {
			printf("TH06NC: input update entry at RVA 0x%llX "
				"does not match\n",
				(unsigned long long)kInputUpdateRva);
		}

		static const uint8_t expected_input_task_107[] = {
			0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83,
			0xEC, 0x20, 0x48, 0x8B, 0xF9,
		};
		static const uint8_t expected_input_task_108[] = {
			0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74,
			0x24, 0x18, 0x57, 0x48, 0x81, 0xEC, 0x00, 0x01,
			0x00, 0x00, 0x48, 0x8B, 0xF9,
		};
		const uint8_t* expected_input_task =
			game_version == X64Game::Th06ncV108
				? expected_input_task_108 : expected_input_task_107;
		const size_t expected_input_task_size =
			game_version == X64Game::Th06ncV108
				? sizeof(expected_input_task_108)
				: sizeof(expected_input_task_107);
		uint8_t* input_task = game_address(kInputTaskRva);
		if (memcmp(input_task, expected_input_task,
				expected_input_task_size) == 0) {
			input_task_original = (InputTaskFunction)install_x64_detour(
				input_task, (void*)&input_task_hook,
				expected_input_task_size);
			input_task_hook_installed =
				input_task_original != nullptr;
		}
		if (!input_task_hook_installed) {
			printf("TH06NC: input task at RVA 0x%llX does not match\n",
				(unsigned long long)kInputTaskRva);
		}
	} else {
		uint8_t* input_update_call = game_address(kInputUpdateCallRva);
		if (call_targets(input_update_call, game_base + kInputUpdateRva)) {
			input_update_original =
				(InputUpdateFunction)game_address(kInputUpdateRva);
			patch_call(input_update_call, (void*)&input_update_hook);
			input_update_hook_installed = true;
		} else {
			printf("TH06NC: input update call at RVA %p does not match\n",
				(void*)kInputUpdateCallRva);
		}
	}

	if (!thprac_present) {
		replay_fast_rate_hook_installed = install_replay_fast_rate_patch();
		if (!replay_fast_rate_hook_installed) {
			printf("TH06NC: replay fast-forward rate patch at RVA %p does not match\n",
				(void*)kReplayFastLoopCompareRva);
		}
	}

	if (!thprac_present && install_replay_rate_text_patch()) {
		static const uint8_t expected_indicator_107a[] = {
			0x40, 0x53, 0x48, 0x81, 0xEC, 0x60, 0x01, 0x00, 0x00,
		};
		static const uint8_t expected_indicator_107b[] = {
			0x4C, 0x8B, 0xDC, 0x55, 0x48, 0x81, 0xEC, 0x70,
			0x01, 0x00, 0x00,
		};
		static const uint8_t expected_indicator_108[] = {
			0x40, 0x55, 0x41, 0x56, 0x48, 0x8D, 0x6C, 0x24, 0x98,
		};
		const uint8_t* expected_indicator =
			game_version == X64Game::Th06ncV108
				? expected_indicator_108
				: kInlineRenderChain ? expected_indicator_107b
					: expected_indicator_107a;
		uint8_t* indicator = game_address(kReplayIndicatorRva);
		if (memcmp(indicator, expected_indicator,
				kReplayIndicatorStolenBytes) == 0) {
			replay_indicator_original =
				(ReplayIndicatorFunction)install_x64_detour(
					indicator, (void*)&replay_indicator_hook,
					kReplayIndicatorStolenBytes);
			replay_indicator_hook_installed =
				replay_indicator_original != nullptr;
		}
	}
	if (game_version == X64Game::Th06ncV108 &&
		!install_replay_slow_native_branch()) {
		printf("TH06NC: replay slow native branch at RVA 0x%llX "
			"does not match\n",
			(unsigned long long)kReplayRateBranchRva);
	}
	if (kHudTextFlushCallRva != 0) {
		uint8_t* flush_call = game_address(kHudTextFlushCallRva);
		if (call_targets(flush_call, game_base + kHudTextFlushRva)) {
			patch_call(flush_call, (void*)&hud_text_flush_hook);
			hud_text_flush_hook_installed = true;
		} else {
			printf("TH06NC: HUD text flush call at RVA 0x%llX "
				"does not match\n",
				(unsigned long long)kHudTextFlushCallRva);
		}
	}

	if (X64Config::ForceFlipDiscard) {
		uint8_t* factory2_call =
			game_address(kFactory2SwapChainCallRva);
		uint8_t* factory1_call =
			game_address(kFactory1SwapChainCallRva);
		if (kFactory2SwapChainCallRva != 0) {
			create_swapchain_for_hwnd_original =
				(CreateSwapChainForHwndFunction)game_address(
					kFactory2SwapChainWrapperRva);
			if (call_targets(factory2_call,
					game_base + kFactory2SwapChainWrapperRva)) {
				patch_call(factory2_call,
					(void*)&create_swapchain_for_hwnd_flip);
				flip_discard_hook_installed = true;
			} else {
				printf("TH06NC: DXGI factory2 swap-chain call at RVA %p does not match\n",
					(void*)kFactory2SwapChainCallRva);
			}
			if (kFactory2SwapChainAltCallRva != 0) {
				uint8_t* alt_factory2_call =
					game_address(kFactory2SwapChainAltCallRva);
				if (call_targets(alt_factory2_call,
						game_base + kFactory2SwapChainWrapperRva)) {
					patch_call(alt_factory2_call,
						(void*)&create_swapchain_for_hwnd_flip);
					flip_discard_hook_installed = true;
				} else {
					printf("TH06NC: alternate DXGI factory2 "
						"swap-chain call at RVA %p does not match\n",
						(void*)kFactory2SwapChainAltCallRva);
				}
			}
		}
		create_swapchain_original =
			(CreateSwapChainFunction)game_address(
				kFactory1SwapChainWrapperRva);
		if (call_targets(factory1_call,
				game_base + kFactory1SwapChainWrapperRva)) {
			patch_call(factory1_call, (void*)&create_swapchain_flip);
			flip_discard_hook_installed = true;
		} else {
			printf("TH06NC: legacy DXGI swap-chain call at RVA %p does not match\n",
				(void*)kFactory1SwapChainCallRva);
		}
	}

	if (!d3d11_install_screen_change_hook(
			game_base + kScreenChangeModeRva)) {
		printf("TH06NC: screen mode change at RVA 0x%llX does not match\n",
			(unsigned long long)kScreenChangeModeRva);
	}

	uint8_t* d3d11_present_call = game_address(kPresentCallRva);
	if (!call_targets(d3d11_present_call,
			game_base + kPresentWrapperRva) ||
		!d3d11_install_present_hook((uintptr_t)d3d11_present_call)) {
		printf("TH06NC: D3D11 Present call at RVA %p does not match\n",
			(void*)kPresentCallRva);
		return;
	}

	if (kInlineRenderChain) {
		uint8_t* render_call = game_address(kFrameRenderCallRva);
		uint8_t* render_skip = game_address(kInlineRenderSkipRva);
		if (call_targets(render_call, game_base + 0x19D0) &&
			render_skip[0] == 0xF3 && render_skip[1] == 0x0F &&
			render_skip[2] == 0x10 && render_skip[3] == 0x15) {
			patch_call(render_call, (void*)&frame_begin);
			patch_jmp(render_skip,
				game_address(kInlineRenderResumeRva));
		} else {
			printf("TH06NC: inline render chain at RVA %p "
				"does not match\n", (void*)kFrameRenderCallRva);
		}
	} else {
		uint8_t* render_call = game_address(kFrameRenderCallRva);
		if (call_targets(render_call, game_base + kRenderChainRva)) {
			patch_call(render_call, (void*)&frame_begin);
		} else {
			printf("TH06NC: render-chain call at RVA %p does not match\n",
				(void*)kFrameRenderCallRva);
		}
	}

	if (kInlineRenderChain) {
		transition_gate_installed = true;
	} else if (game_version == X64Game::Th06ncV108) {
		transition_gate_installed = install_transition_gate_108();
		if (!transition_gate_installed) {
			printf("TH06NC: transition gate at RVA 0x26A87 "
				"does not match\n");
		}
	} else {
		transition_gate_installed = install_transition_gate_107a();
		if (!transition_gate_installed) {
			printf("TH06NC: transition gate at RVA 0x3C047 "
				"does not match\n");
		}
	}

	// thprac hooks the same ON_TICK_CALL site for its own replay slowdown.
	// Never replace a hook thprac has already installed there.
	uint8_t* update_call = game_address(kGameUpdateCallRva);
	if (call_targets(update_call, game_base + kUpdateChainRva)) {
		patch_call(update_call, (void*)&update_chain_hook);
		update_chain_hook_installed = true;
	} else if (thprac_present) {
		printf("TH06NC: update-chain call is owned by thprac\n");
	} else {
		printf("TH06NC: update-chain call at RVA %p does not match\n",
			(void*)kGameUpdateCallRva);
	}
	if (kReplayFastCallRva != 0 && update_chain_hook_installed) {
		uint8_t* fast_call = game_address(kReplayFastCallRva);
		if (call_targets(fast_call, game_base + kUpdateChainRva)) {
			patch_call(fast_call, (void*)&replay_fast_update_hook);
			replay_fast_call_hook_installed = true;
		} else {
			printf("TH06NC: replay fast update call at RVA %p "
				"does not match\n", (void*)kReplayFastCallRva);
		}
	}
	if (!install_logic_update_hook()) {
		printf("TH06NC: logic update entry hook at RVA 0x%llX "
			"does not match\n", (unsigned long long)kUpdateChainRva);
	}

	uint8_t* finish_call = game_address(kFrameFinishCallRva);
	if (call_targets(finish_call, game_base + kScreenFlipRva)) {
		patch_call(finish_call, (void*)&frame_finish);
	} else {
		printf("TH06NC: ScreenFlip call at RVA %p does not match\n",
			(void*)kFrameFinishCallRva);
	}
	if (kFrameFinishAltCallRva != 0) {
		uint8_t* alt_finish_call =
			game_address(kFrameFinishAltCallRva);
		if (call_targets(alt_finish_call, game_base + kScreenFlipRva)) {
			patch_call(alt_finish_call, (void*)&frame_finish);
		} else {
			printf("TH06NC: alternate ScreenFlip call at RVA %p "
				"does not match\n", (void*)kFrameFinishAltCallRva);
		}
	}

	uint8_t* compose_call = game_address(kFrameComposeCallRva);
	if (call_targets(compose_call, game_base + kFrameComposeRva)) {
		frame_compose_original =
			(FrameComposeFunction)game_address(kFrameComposeRva);
		patch_call(compose_call, (void*)&frame_compose_hook);
		frame_compose_hook_installed = true;
	} else {
		printf("TH06NC: frame compose call at RVA %p does not match\n",
			(void*)kFrameComposeCallRva);
	}

	uint8_t* limiter = game_address(kGameFrameLimiterRva);
	if (limiter[0] == 0xFF && limiter[1] == 0x15) {
		patch_jmp(limiter, game_address(kAfterGameFrameLimiterRva));
		const uint8_t nop = 0x90;
		patch_bytes(limiter + 5, (void*)&nop, sizeof(nop));
	} else {
		printf("TH06NC: built-in frame limiter at RVA %p does not match\n",
			(void*)kGameFrameLimiterRva);
	}

	printf("TH06NC: %ls runtime entry installed, interpolation %d/%u, "
		"bullets and lasers %d\n", game_name(game_version),
		X64Config::Interpolation,
		X64Config::InterpolationFPS,
		X64Config::InterpolateBulletsAndLasers ? 1 : 0);
	synchronize_thprac_compatibility();
}

FPSTarget th06nc_replay_callback() {
	return FPSTarget::Game;
}

void th06nc_apply_replay_fast_rate() {
	apply_replay_fast_rate(X64Config::ReplayFastRate);
}

void th06nc_install_patches_107a() {
	configure_th06nc_version(X64Game::Th06ncV107a);
	th06nc_install_patches();
}

void th06nc_install_patches_107b() {
	configure_th06nc_version(X64Game::Th06ncV107b);
	th06nc_install_patches();
}

void th06nc_install_patches_108() {
	configure_th06nc_version(X64Game::Th06ncV108);
	th06nc_install_patches();
}
