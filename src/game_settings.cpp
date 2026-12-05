#include "game_settings.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cwchar>

namespace {

// These offsets are for the current BG3 build (4.1.1.7631656 / file
// 4.76.31.656). They are the camera bools in ls::GlobalSwitches.
constexpr size_t kRotationLockedOffset = 0x65C;
constexpr size_t kCloseUpDialogOffset = 0x65D;
constexpr size_t kDynamicCombatCameraOffset = 0x65E;
constexpr size_t kAttackCameraOffset = 0x660;
constexpr size_t kOtherPlayersAttackCameraOffset = 0x661;
constexpr size_t kFlyFollowOffset = 0x662;

// Pattern from the public BG3SE binary mappings for ls::GlobalSwitches.
// The two 4-byte displacements are wildcards.
constexpr uint8_t kGlobalSwitchesPattern[] = {
    0x48, 0x89, 0x44, 0x24, 0x58, 0x0F, 0xB7, 0xF2, 0x48, 0x8B,
    0xE9, 0x45, 0x33, 0xFF, 0x48, 0x8B, 0x05, 0x00, 0x00, 0x00,
    0x00, 0x4C, 0x8B, 0xB0, 0x98, 0x00, 0x00, 0x00, 0x48, 0x8B,
    0x05, 0x00, 0x00, 0x00, 0x00, 0x44, 0x38, 0xB8, 0x11, 0x01,
    0x00, 0x00, 0x75, 0x7E};

constexpr uint8_t kGlobalSwitchesMask[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00,
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF};

constexpr size_t kPatternSize = sizeof(kGlobalSwitchesPattern);

uint8_t** g_global_switches_slot = nullptr;
bool g_scan_attempted = false;

struct TextSection {
  uint8_t* data = nullptr;
  size_t size = 0;
};

TextSection GetTextSection() {
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
  if (base == nullptr) {
    return {};
  }

  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return {};
  }

  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
    return {};
  }

  auto* section = IMAGE_FIRST_SECTION(nt);
  for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
    const char* name = reinterpret_cast<const char*>(section[i].Name);
    if (name[0] == '.' && name[1] == 't' && name[2] == 'e' && name[3] == 'x' &&
        name[4] == 't' && name[5] == '\0') {
      return {base + section[i].VirtualAddress, section[i].Misc.VirtualSize};
    }
  }

  return {};
}

void FindGlobalSwitches() {
  if (g_scan_attempted) {
    return;
  }
  g_scan_attempted = true;

  const TextSection text = GetTextSection();
  if (text.data == nullptr || text.size < kPatternSize) {
    return;
  }

  for (size_t i = 0; i + kPatternSize <= text.size; ++i) {
    bool matches = true;
    for (size_t j = 0; j < kPatternSize; ++j) {
      if ((text.data[i + j] & kGlobalSwitchesMask[j]) !=
          (kGlobalSwitchesPattern[j] & kGlobalSwitchesMask[j])) {
        matches = false;
        break;
      }
    }

    if (!matches) {
      continue;
    }

    const int32_t displacement =
        *reinterpret_cast<const int32_t*>(text.data + i + 31);
    uint8_t* slot_address = text.data + i + 35 + displacement;
    g_global_switches_slot = reinterpret_cast<uint8_t**>(slot_address);
    return;
  }
}

uint8_t* GetGlobalSwitches() {
  FindGlobalSwitches();
  if (g_global_switches_slot == nullptr) {
    return nullptr;
  }
  return *g_global_switches_slot;
}

bool ReadBool(uint8_t* base, size_t offset) {
  return *reinterpret_cast<uint8_t*>(base + offset) != 0;
}

void WriteBool(uint8_t* base, size_t offset, bool value) {
  *reinterpret_cast<uint8_t*>(base + offset) = value ? 1 : 0;
}

}  // namespace

CameraSettings ReadCameraSettings() {
  CameraSettings settings{};

  uint8_t* global_switches = GetGlobalSwitches();
  if (global_switches == nullptr) {
    return settings;
  }

  settings.available = true;
  settings.global_switches =
      reinterpret_cast<uintptr_t>(global_switches);
  settings.rotation_locked = ReadBool(global_switches, kRotationLockedOffset);
  settings.close_up_dialog = ReadBool(global_switches, kCloseUpDialogOffset);
  settings.dynamic_combat_camera =
      ReadBool(global_switches, kDynamicCombatCameraOffset);
  settings.attack_camera = ReadBool(global_switches, kAttackCameraOffset);
  settings.other_players_attack_camera =
      ReadBool(global_switches, kOtherPlayersAttackCameraOffset);
  settings.fly_follow = ReadBool(global_switches, kFlyFollowOffset);
  return settings;
}

bool SetDynamicCombatCamera(bool value) {
  uint8_t* global_switches = GetGlobalSwitches();
  if (global_switches == nullptr) {
    return false;
  }

  WriteBool(global_switches, kDynamicCombatCameraOffset, value);
  return true;
}

void DumpGlobalSwitches() {
  uint8_t* global_switches = GetGlobalSwitches();
  if (global_switches == nullptr) {
    return;
  }

  HMODULE module = nullptr;
  if (!GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          reinterpret_cast<LPCWSTR>(&DumpGlobalSwitches), &module) ||
      module == nullptr) {
    return;
  }

  wchar_t path[MAX_PATH]{};
  if (GetModuleFileNameW(module, path, MAX_PATH) == 0) {
    return;
  }

  wchar_t* filename = std::wcsrchr(path, L'\\');
  if (filename != nullptr) {
    std::wcscpy(filename + 1, L"CameraNonsenseFix.gs.txt");
  } else {
    std::wcscpy(path, L"CameraNonsenseFix.gs.txt");
  }

  FILE* file = _wfopen(path, L"w");
  if (file == nullptr) {
    return;
  }

  std::fwprintf(file, L"gs=0x%llX\n",
                static_cast<unsigned long long>(
                    reinterpret_cast<uintptr_t>(global_switches)));

  constexpr size_t kDumpStart = 0x400;
  constexpr size_t kDumpEnd = 0x800;
  for (size_t offset = kDumpStart; offset < kDumpEnd; offset += 16) {
    std::fwprintf(file, L"%04X:", static_cast<unsigned>(offset));
    for (size_t i = 0; i < 16; ++i) {
      std::fwprintf(file, L" %02X",
                    static_cast<unsigned>(global_switches[offset + i]));
    }
    std::fwprintf(file, L"\n");
  }

  std::fclose(file);
}
