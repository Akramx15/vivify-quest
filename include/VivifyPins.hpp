#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace Vivify {

// Strong GC handles on the Unity objects Vivify keeps in its own C++ containers.
// A pinned wrapper stays valid after destruction so liveness checks return false
// instead of reading freed managed memory.
class ObjectPins {
 public:
  // Wide enough for both Unity 2021's uint32_t handle and Unity 6's void* Il2CppGCHandle.
  using Handle = uintptr_t;
  using NewHandle = Handle (*)(void* object);
  using FreeHandle = void (*)(Handle handle);

  // Default functions use il2cpp gchandle_new (strong, non-pinning) and gchandle_free.
  ObjectPins();
  ObjectPins(NewHandle newHandle, FreeHandle freeHandle);
  ~ObjectPins();
  ObjectPins(ObjectPins const&) = delete;
  ObjectPins& operator=(ObjectPins const&) = delete;

  // Null is ignored; an object already pinned is not pinned twice.
  void Pin(void const* object);
  void ReleaseAll();
  size_t Count() const { return _handles.size(); }

 private:
  NewHandle _new;
  FreeHandle _free;
  std::unordered_map<void const*, Handle> _handles;
};

}  // namespace Vivify
