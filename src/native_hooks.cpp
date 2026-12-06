#include "native_hooks.h"

#include <windows.h>

#include <MinHook.h>

#include <cstdint>
#include <cstring>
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

struct Vec3 {
  float x;
  float y;
  float z;
};

using EventFn = int (*)(void*, uint32_t, OsiArgumentDesc*);
using GetMappingsFn = void (*)(void*, MappingInfo**, uint32_t*);
using CommitCameraFn = void (*)(void*, void const*, Vec3 const&, Vec3 const&);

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

EventFn g_event_original = nullptr;
GetMappingsFn g_get_mappings = nullptr;
CommitCameraFn g_commit_camera_original = nullptr;

std::once_flag g_event_ids_once;
uint32_t g_turn_started_id = 0;
uint32_t g_turn_ended_id = 0;
uint32_t g_combat_started_id = 0;
uint32_t g_combat_ended_id = 0;

std::mutex g_camera_mutex;
Vec3 g_last_camera_target{};
bool g_has_last_camera_target = false;
NativeHookStatus g_status;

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
    }
  }

  NativeLog(L"osiris: TurnStarted=%u TurnEnded=%u CombatStarted=%u CombatEnded=%u",
            g_turn_started_id, g_turn_ended_id, g_combat_started_id,
            g_combat_ended_id);
}

const char* FirstStringArgument(OsiArgumentDesc* args) {
  if (args == nullptr) {
    return nullptr;
  }
  return args->Value.String;
}

int HookEvent(void* osiris, uint32_t function_id, OsiArgumentDesc* args) {
  std::call_once(g_event_ids_once, ResolveEventIds, osiris);

  const char* name = nullptr;
  if (function_id != 0 && function_id == g_turn_started_id) {
    name = "TURN START";
  } else if (function_id != 0 && function_id == g_turn_ended_id) {
    name = "TURN END";
  } else if (function_id != 0 && function_id == g_combat_started_id) {
    name = "COMBAT START";
  } else if (function_id != 0 && function_id == g_combat_ended_id) {
    name = "COMBAT END";
  }

  if (name != nullptr) {
    const char* value = FirstStringArgument(args);
    NativeLog(L"%hs %hs", name, value == nullptr ? "(null)" : value);
  }

  return g_event_original(osiris, function_id, args);
}

void HookCommitCamera(void* self, void const* entity, Vec3 const& eye,
                      Vec3 const& target) {
  {
    std::lock_guard<std::mutex> lock(g_camera_mutex);
    const float dx = target.x - g_last_camera_target.x;
    const float dy = target.y - g_last_camera_target.y;
    const float dz = target.z - g_last_camera_target.z;
    const float distance_sq = dx * dx + dy * dy + dz * dz;

    if (!g_has_last_camera_target || distance_sq > 0.0025f) {
      g_last_camera_target = target;
      g_has_last_camera_target = true;
      NativeLog(L"CAMERA self=%p entity=%p eye=(%.3f, %.3f, %.3f) target=(%.3f, %.3f, %.3f)",
                self, entity, eye.x, eye.y, eye.z, target.x, target.y,
                target.z);
    }
  }

  g_commit_camera_original(self, entity, eye, target);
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

  NativeLog(L"osiris: Event hook installed");
  return true;
}

bool InstallCameraHook() {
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

}  // namespace

void InstallNativeHooks() {
  const MH_STATUS init_status = MH_Initialize();
  if (init_status != MH_OK && init_status != MH_ERROR_ALREADY_INITIALIZED) {
    NativeLog(L"hooks: MH_Initialize failed: %d", init_status);
    return;
  }

  const bool osiris_hooked = InstallOsirisHook();
  const bool camera_hooked = InstallCameraHook();
  g_status.osiris_event = osiris_hooked;
  g_status.camera_commit = camera_hooked;

  if (osiris_hooked || camera_hooked) {
    const MH_STATUS enable_status = MH_EnableHook(MH_ALL_HOOKS);
    if (enable_status != MH_OK) {
      NativeLog(L"hooks: MH_EnableHook failed: %d", enable_status);
    } else {
      NativeLog(L"hooks: enabled (osiris=%d camera=%d)", osiris_hooked,
                camera_hooked);
    }
  }
}

NativeHookStatus GetNativeHookStatus() { return g_status; }
