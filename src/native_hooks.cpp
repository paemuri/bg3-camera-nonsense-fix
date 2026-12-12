#include "native_hooks.h"

#include <windows.h>

#include <MinHook.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <mutex>

#include "native_log.h"

namespace {

struct OsiArgumentValue {
  union {
    const char* String;
    int32_t Int32;
    int64_t Int64;
    float Float;
  };
  uint16_t TypeId;
  bool Unknown;
};

struct OsiArgumentDesc {
  OsiArgumentDesc* NextParam;
  OsiArgumentValue Value;
};

struct MappingInfo {
  const char* Name;
  uint32_t Id;
  uint32_t NumParams;
  uint8_t* ParamTypes;
};

struct DivFunctions {
  void* unknown0;
  bool (*Call)(uint32_t, OsiArgumentDesc*);
  bool (*Query)(uint32_t, OsiArgumentDesc*);
  void (*ErrorMessage)(const char*);
  void (*Assert)(bool, const char*, bool);
};

struct Vec3 {
  float x;
  float y;
  float z;
};

using EventFn = int (*)(void*, uint32_t, OsiArgumentDesc*);
using GetMappingsFn = void (*)(void*, MappingInfo**, uint32_t*);
using CommitCameraFn = void (*)(void*, void const*, Vec3 const&, Vec3 const&);
using UpdateCameraFn = void (*)(void*, void*, void const*, void*);
using RegisterDivFn = void (*)(void*, void*);

template <typename T>
LPVOID ToLPVOID(T value) {
  union {
    T typed;
    LPVOID raw;
  } conversion{};
  conversion.typed = value;
  return conversion.raw;
}

template <typename T>
T FromLPVOID(LPVOID value) {
  union {
    T typed;
    LPVOID raw;
  } conversion{};
  conversion.raw = value;
  return conversion.typed;
}

constexpr uint8_t kCommitCameraPattern[] = {
    0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C,
    0x24, 0x20, 0x57, 0x41, 0x56, 0x41, 0x57};

constexpr uint8_t kUpdateCameraPattern[] = {
    0x48, 0x8B, 0xC4, 0x4C, 0x89, 0x48, 0x20, 0x4C,
    0x89, 0x40, 0x18, 0x48, 0x89, 0x50, 0x10, 0x55};

// Call site used by Native Camera Tweaks to locate the gameplay camera update.
constexpr uint8_t kUpdateCameraCallPattern[] = {
    0xE8, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x8D, 0xF8, 0x04, 0x00,
    0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0xE9, 0xAF, 0xFD, 0xFF, 0xFF};

constexpr uint8_t kUpdateCameraCallMask[] = {
    0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

EventFn g_event_original = nullptr;
GetMappingsFn g_get_mappings = nullptr;
CommitCameraFn g_commit_camera_original = nullptr;
UpdateCameraFn g_update_camera_original = nullptr;
RegisterDivFn g_register_div_original = nullptr;
DivFunctions* g_div_functions = nullptr;

std::once_flag g_event_ids_once;
uint32_t g_turn_started_id = 0;
uint32_t g_turn_ended_id = 0;
uint32_t g_combat_started_id = 0;
uint32_t g_combat_ended_id = 0;
uint32_t g_user_avatar_created_id = 0;
uint32_t g_get_current_character_id = 0;
std::atomic<int16_t> g_local_user_id{1};
std::atomic<bool> g_query_local_on_turn{false};
std::atomic<bool> g_div_missing_logged{false};

std::mutex g_camera_mutex;
Vec3 g_last_camera_target{};
bool g_has_last_camera_target = false;
std::atomic<uint64_t> g_commit_camera_calls{0};
std::atomic<uint64_t> g_update_camera_calls{0};
NativeHookStatus g_status;

bool IsReadableMemory(const void* pointer, size_t size);

void DumpBytes(const wchar_t* label, const void* pointer, size_t size) {
  if (!IsReadableMemory(pointer, size)) {
    NativeLog(L"%ls %p unreadable", label, pointer);
    return;
  }

  NativeLog(L"%ls %p", label, pointer);
  auto* bytes = static_cast<const uint8_t*>(pointer);
  for (size_t offset = 0; offset < size; offset += 16) {
    wchar_t line[256]{};
    int position = std::swprintf(line, std::size(line), L"%04X:",
                                 static_cast<unsigned>(offset));
    for (size_t i = 0; i < 16 && offset + i < size; ++i) {
      position += std::swprintf(line + position,
                                std::size(line) - position, L" %02X",
                                static_cast<unsigned>(bytes[offset + i]));
    }
    NativeLog(L"%ls", line);
  }
}

bool IsReadableMemory(const void* pointer, size_t size) {
  if (pointer == nullptr) {
    return false;
  }

  MEMORY_BASIC_INFORMATION info{};
  if (VirtualQuery(pointer, &info, sizeof(info)) == 0 ||
      info.State != MEM_COMMIT ||
      (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
    return false;
  }

  const uintptr_t base = reinterpret_cast<uintptr_t>(info.BaseAddress);
  const uintptr_t address = reinterpret_cast<uintptr_t>(pointer);
  return address >= base && address + size <= base + info.RegionSize;
}

uint8_t* FindPatternInText(const uint8_t* pattern, size_t pattern_size) {
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
  if (base == nullptr) {
    return nullptr;
  }

  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return nullptr;
  }

  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
    return nullptr;
  }

  auto* section = IMAGE_FIRST_SECTION(nt);
  for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
    const char* name = reinterpret_cast<const char*>(section[i].Name);
    if (name[0] != '.' || name[1] != 't' || name[2] != 'e' || name[3] != 'x' ||
        name[4] != 't' || name[5] != '\0') {
      continue;
    }

    uint8_t* data = base + section[i].VirtualAddress;
    const size_t size = section[i].Misc.VirtualSize;
    if (size < pattern_size) {
      return nullptr;
    }

    for (size_t offset = 0; offset + pattern_size <= size; ++offset) {
      if (std::memcmp(data + offset, pattern, pattern_size) == 0) {
        return data + offset;
      }
    }
  }

  return nullptr;
}

uint8_t* FindPatternInTextMasked(const uint8_t* pattern, const uint8_t* mask,
                                 size_t pattern_size) {
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
  if (base == nullptr) {
    return nullptr;
  }

  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return nullptr;
  }

  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
    return nullptr;
  }

  auto* section = IMAGE_FIRST_SECTION(nt);
  for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
    const char* name = reinterpret_cast<const char*>(section[i].Name);
    if (name[0] != '.' || name[1] != 't' || name[2] != 'e' || name[3] != 'x' ||
        name[4] != 't' || name[5] != '\0') {
      continue;
    }

    uint8_t* data = base + section[i].VirtualAddress;
    const size_t size = section[i].Misc.VirtualSize;
    if (size < pattern_size) {
      return nullptr;
    }

    for (size_t offset = 0; offset + pattern_size <= size; ++offset) {
      bool matches = true;
      for (size_t j = 0; j < pattern_size; ++j) {
        if ((data[offset + j] & mask[j]) != (pattern[j] & mask[j])) {
          matches = false;
          break;
        }
      }
      if (matches) {
        return data + offset;
      }
    }
  }

  return nullptr;
}

void ResolveEventIds(void* osiris) {
  if (g_get_mappings == nullptr) {
    return;
  }

  MappingInfo* mappings = nullptr;
  uint32_t count = 0;
  g_get_mappings(osiris, &mappings, &count);
  if (mappings == nullptr) {
    NativeLog(L"osiris: GetFunctionMappings returned no mappings");
    return;
  }

  for (uint32_t i = 0; i < count; ++i) {
    if (mappings[i].Name == nullptr) {
      continue;
    }

    if (std::strcmp(mappings[i].Name, "TurnStarted") == 0) {
      g_turn_started_id = mappings[i].Id;
    } else if (std::strcmp(mappings[i].Name, "TurnEnded") == 0) {
      g_turn_ended_id = mappings[i].Id;
    } else if (std::strcmp(mappings[i].Name, "CombatStarted") == 0) {
      g_combat_started_id = mappings[i].Id;
    } else if (std::strcmp(mappings[i].Name, "CombatEnded") == 0) {
      g_combat_ended_id = mappings[i].Id;
    } else if (std::strcmp(mappings[i].Name, "UserAvatarCreated") == 0) {
      g_user_avatar_created_id = mappings[i].Id;
    } else if (std::strcmp(mappings[i].Name, "GetCurrentCharacter") == 0) {
      g_get_current_character_id = mappings[i].Id;
    }
  }

  NativeLog(
      L"osiris: TurnStarted=%u TurnEnded=%u CombatStarted=%u CombatEnded=%u "
      L"UserAvatarCreated=%u GetCurrentCharacter=%u",
      g_turn_started_id, g_turn_ended_id, g_combat_started_id,
      g_combat_ended_id, g_user_avatar_created_id,
      g_get_current_character_id);
}

OsiArgumentDesc* ArgumentAt(OsiArgumentDesc* args, uint32_t index) {
  while (args != nullptr && index > 0) {
    args = args->NextParam;
    --index;
  }
  return args;
}

const char* StringArgumentAt(OsiArgumentDesc* args, uint32_t index) {
  OsiArgumentDesc* argument = ArgumentAt(args, index);
  return argument == nullptr ? nullptr : argument->Value.String;
}

int32_t IntArgumentAt(OsiArgumentDesc* args, uint32_t index) {
  OsiArgumentDesc* argument = ArgumentAt(args, index);
  return argument == nullptr ? 0 : argument->Value.Int32;
}

bool IsPlayerCharacter(const char* guid) {
  if (guid == nullptr) {
    return false;
  }
  return std::strncmp(guid, "S_Player_", 9) == 0 ||
         std::strstr(guid, "_Player_") != nullptr;
}

void HookRegisterDiv(void* osiris, void* functions) {
  g_div_functions = reinterpret_cast<DivFunctions*>(functions);
  if (g_div_functions != nullptr) {
    NativeLog(L"osiris: DivFunctions captured at %p call=%p query=%p error=%p assert=%p",
              g_div_functions, g_div_functions->Call, g_div_functions->Query,
              g_div_functions->ErrorMessage, g_div_functions->Assert);
    DumpBytes(L"osiris: DivFunctions dump", functions, 0x40);
  } else {
    NativeLog(L"osiris: DivFunctions captured as null");
  }
  g_register_div_original(osiris, functions);
}

bool QueryCurrentCharacter(int16_t user_id, char* buffer, size_t buffer_size) {
  if (g_div_functions == nullptr || g_div_functions->Query == nullptr ||
      g_get_current_character_id == 0) {
    if (!g_div_missing_logged.exchange(true)) {
      NativeLog(L"osiris: GetCurrentCharacter query unavailable");
    }
    return false;
  }

  OsiArgumentDesc args[2]{};
  args[0].Value.TypeId = 1;  // Integer
  args[0].Value.Int32 = user_id;
  args[0].NextParam = &args[1];
  args[1].Value.TypeId = 5;  // GuidString
  args[1].Value.String = nullptr;

  if (!g_div_functions->Query(g_get_current_character_id, args) ||
      args[1].Value.String == nullptr) {
    return false;
  }

  std::strncpy(buffer, args[1].Value.String, buffer_size - 1);
  buffer[buffer_size - 1] = '\0';
  return true;
}

int HookEvent(void* osiris, uint32_t function_id, OsiArgumentDesc* args) {
  std::call_once(g_event_ids_once, ResolveEventIds, osiris);

  if (function_id != 0 && function_id == g_combat_started_id) {
    g_query_local_on_turn.store(true);
  }

  if (function_id != 0 && function_id == g_turn_started_id &&
      g_query_local_on_turn.exchange(false)) {
    char local_character[128]{};
    if (QueryCurrentCharacter(g_local_user_id.load(), local_character,
                              sizeof(local_character))) {
      NativeLog(L"LOCAL CHARACTER %hs", local_character);
    }
  }

  if (function_id != 0 && function_id == g_turn_started_id) {
    const char* guid = StringArgumentAt(args, 0);
    if (IsPlayerCharacter(guid)) {
      NativeLog(L"TURN START %hs", guid);
    }
  } else if (function_id != 0 && function_id == g_turn_ended_id) {
    const char* guid = StringArgumentAt(args, 0);
    if (IsPlayerCharacter(guid)) {
      NativeLog(L"TURN END %hs", guid);
    }
  } else if (function_id != 0 && function_id == g_combat_started_id) {
    const char* guid = StringArgumentAt(args, 0);
    NativeLog(L"COMBAT START %hs", guid == nullptr ? "(null)" : guid);
  } else if (function_id != 0 && function_id == g_combat_ended_id) {
    const char* guid = StringArgumentAt(args, 0);
    NativeLog(L"COMBAT END %hs", guid == nullptr ? "(null)" : guid);
  } else if (function_id != 0 && function_id == g_user_avatar_created_id) {
    const char* avatar = StringArgumentAt(args, 1);
    const char* daisy = StringArgumentAt(args, 2);
    NativeLog(L"USER AVATAR user=%d avatar=%hs daisy=%hs",
              IntArgumentAt(args, 0), avatar == nullptr ? "(null)" : avatar,
              daisy == nullptr ? "(null)" : daisy);
  }

  return g_event_original(osiris, function_id, args);
}

void HookCommitCamera(void* self, void const* entity, Vec3 const& eye,
                      Vec3 const& target) {
  const uint64_t call = g_commit_camera_calls.fetch_add(1) + 1;

  {
    std::lock_guard<std::mutex> lock(g_camera_mutex);
    const float dx = target.x - g_last_camera_target.x;
    const float dy = target.y - g_last_camera_target.y;
    const float dz = target.z - g_last_camera_target.z;
    const float distance_sq = dx * dx + dy * dy + dz * dz;

    const bool should_log =
        call <= 20 || !g_has_last_camera_target || distance_sq > 0.0025f;
    if (should_log) {
      g_last_camera_target = target;
      g_has_last_camera_target = true;
      NativeLog(
          L"CAMERA CALL #%llu self=%p entity=%p eye=(%.3f, %.3f, %.3f) "
          L"target=(%.3f, %.3f, %.3f)",
          static_cast<unsigned long long>(call), self, entity, eye.x, eye.y,
          eye.z, target.x, target.y, target.z);
    }
  }

  g_commit_camera_original(self, entity, eye, target);
}

void HookUpdateCamera(void* a1, void* a2, void const* a3, void* a4) {
  const uint64_t call = g_update_camera_calls.fetch_add(1) + 1;

  if (call == 1) {
    DumpBytes(L"UPDATE DUMP a1", a1, 0x80);
    DumpBytes(L"UPDATE DUMP a2", a2, 0x80);
    DumpBytes(L"UPDATE DUMP a4", a4, 0x80);
  }

  void* player = nullptr;
  int16_t player_id = -1;
  if (IsReadableMemory(a4, 0x18)) {
    auto* object = static_cast<uint8_t*>(a4);
    player = *reinterpret_cast<void**>(object + 0x10);
    if (IsReadableMemory(player, 0x3C)) {
      player_id = *reinterpret_cast<int16_t*>(static_cast<uint8_t*>(player) +
                                              0x38);
    }
    if (call <= 3) {
      DumpBytes(L"UPDATE DUMP player", player, 0x100);
    }
  }

  if (player_id > 0) {
    g_local_user_id.store(player_id);
  }

  if (call <= 20) {
    NativeLog(L"UPDATE CALL #%llu a1=%p a2=%p a3=%p a4=%p player=%p playerId=%d",
              static_cast<unsigned long long>(call), a1, a2, a3, a4, player,
              player_id);
  }

  g_update_camera_original(a1, a2, a3, a4);
}

bool InstallOsirisHook() {
  HMODULE osiris = GetModuleHandleW(L"osiris.dll");
  if (osiris == nullptr) {
    osiris = LoadLibraryW(L"osiris.dll");
  }
  if (osiris == nullptr) {
    NativeLog(L"osiris: module not found");
    return false;
  }

  auto* event = GetProcAddress(
      osiris,
      "?Event@COsiris@@QEAA?AW4ReturnCode@osi@@IPEAVCOsiArgumentDesc@@@Z");
  auto* get_mappings = GetProcAddress(
      osiris,
      "?GetFunctionMappings@COsiris@@QEAAXPEAPEAUMappingInfo@@PEAI@Z");
  auto* register_div = GetProcAddress(
      osiris,
      "?RegisterDIVFunctions@COsiris@@QEAAXPEAUTOsirisInitFunction@@@Z");

  if (event == nullptr || get_mappings == nullptr) {
    NativeLog(L"osiris: Event/GetFunctionMappings export not found");
    return false;
  }

  g_get_mappings = reinterpret_cast<GetMappingsFn>(get_mappings);

  LPVOID original = nullptr;
  const MH_STATUS status =
      MH_CreateHook(ToLPVOID(event), ToLPVOID(&HookEvent), &original);
  if (status != MH_OK) {
    NativeLog(L"osiris: MH_CreateHook(Event) failed: %d", status);
    return false;
  }
  g_event_original = FromLPVOID<EventFn>(original);

  if (register_div != nullptr) {
    LPVOID div_original = nullptr;
    const MH_STATUS div_status =
        MH_CreateHook(ToLPVOID(register_div), ToLPVOID(&HookRegisterDiv),
                      &div_original);
    if (div_status == MH_OK) {
      g_register_div_original = FromLPVOID<RegisterDivFn>(div_original);
      NativeLog(L"osiris: RegisterDIVFunctions hook installed");
    } else {
      NativeLog(L"osiris: MH_CreateHook(RegisterDIVFunctions) failed: %d",
                div_status);
    }
  } else {
    NativeLog(L"osiris: RegisterDIVFunctions export not found");
  }

  NativeLog(L"osiris: Event hook installed");
  return true;
}

bool InstallCommitCameraHook() {
  uint8_t* target =
      FindPatternInText(kCommitCameraPattern, sizeof(kCommitCameraPattern));
  if (target == nullptr) {
    NativeLog(L"camera: CommitCamera pattern not found");
    return false;
  }

  LPVOID original = nullptr;
  const MH_STATUS status =
      MH_CreateHook(target, ToLPVOID(&HookCommitCamera), &original);
  if (status != MH_OK) {
    NativeLog(L"camera: MH_CreateHook(CommitCamera) failed: %d", status);
    return false;
  }
  g_commit_camera_original = FromLPVOID<CommitCameraFn>(original);

  NativeLog(L"camera: CommitCamera hook installed at %p", target);
  return true;
}

bool InstallUpdateCameraHook() {
  uint8_t* target = nullptr;
  uint8_t* call_site = FindPatternInTextMasked(
      kUpdateCameraCallPattern, kUpdateCameraCallMask,
      sizeof(kUpdateCameraCallPattern));

  if (call_site != nullptr) {
    const int32_t displacement =
        *reinterpret_cast<const int32_t*>(call_site + 1);
    target = call_site + 5 + displacement;
    NativeLog(L"camera: UpdateCamera call site=%p target=%p", call_site,
              target);
  } else {
    target =
        FindPatternInText(kUpdateCameraPattern, sizeof(kUpdateCameraPattern));
    NativeLog(L"camera: UpdateCamera call-site pattern not found; prologue=%p",
              target);
  }

  if (target == nullptr) {
    NativeLog(L"camera: UpdateCamera target not found");
    return false;
  }

  LPVOID original = nullptr;
  const MH_STATUS status =
      MH_CreateHook(target, ToLPVOID(&HookUpdateCamera), &original);
  if (status != MH_OK) {
    NativeLog(L"camera: MH_CreateHook(UpdateCamera) failed: %d", status);
    return false;
  }
  g_update_camera_original = FromLPVOID<UpdateCameraFn>(original);

  NativeLog(L"camera: UpdateCamera hook installed at %p", target);
  return true;
}

}  // namespace

void InstallNativeHooks() {
  static std::once_flag once;
  std::call_once(once, [] {
    const MH_STATUS init_status = MH_Initialize();
    if (init_status != MH_OK && init_status != MH_ERROR_ALREADY_INITIALIZED) {
      NativeLog(L"hooks: MH_Initialize failed: %d", init_status);
      return;
    }

    g_status.osiris_event = InstallOsirisHook();
    g_status.camera_commit = InstallCommitCameraHook();
    g_status.camera_update = InstallUpdateCameraHook();

    if (g_status.osiris_event || g_status.camera_commit ||
        g_status.camera_update) {
      const MH_STATUS enable_status = MH_EnableHook(MH_ALL_HOOKS);
      if (enable_status != MH_OK) {
        NativeLog(L"hooks: MH_EnableHook failed: %d", enable_status);
      } else {
        NativeLog(L"hooks: enabled (osiris=%d commitCamera=%d updateCamera=%d)",
                  g_status.osiris_event, g_status.camera_commit,
                  g_status.camera_update);
      }
    }
  });
}

NativeHookStatus GetNativeHookStatus() { return g_status; }
