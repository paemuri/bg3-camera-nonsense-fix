#pragma once

#include <cstdint>

struct CameraSettings {
  bool available = false;
  uintptr_t global_switches = 0;
  bool rotation_locked = false;
  bool close_up_dialog = false;
  bool dynamic_combat_camera = false;
  bool attack_camera = false;
  bool other_players_attack_camera = false;
  bool fly_follow = false;
};

CameraSettings ReadCameraSettings();
bool SetDynamicCombatCamera(bool value);
void DumpGlobalSwitches();
