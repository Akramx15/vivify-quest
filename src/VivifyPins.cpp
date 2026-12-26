#include "VivifyPins.hpp"

#ifndef VIVIFY_HOST_TEST
// Ahead of beatsaber-hook / VivifyCompat, which reaches paper2's backtrace.hpp (see main.hpp).
#include <fstream>
#include "VivifyCompat.hpp"
#endif

namespace Vivify {

namespace {

#ifndef VIVIFY_HOST_TEST
ObjectPins::Handle Il2cppNewHandle(void* object) {
  il2cpp_functions::Init();
#ifdef VIVIFY_GAME_1_45_3
  return reinterpret_cast<ObjectPins::Handle>(
      il2cpp_functions::gchandle_new(static_cast<Il2CppObject*>(object), false));
#else
  return static_cast<ObjectPins::Handle>(
      il2cpp_functions::gchandle_new(static_cast<Il2CppObject*>(object), false));
#endif
}

void Il2cppFreeHandle(ObjectPins::Handle handle) {
  il2cpp_functions::Init();
#ifdef VIVIFY_GAME_1_45_3
  il2cpp_functions::gchandle_free(reinterpret_cast<Il2CppGCHandle>(handle));
#else
  il2cpp_functions::gchandle_free(static_cast<uint32_t>(handle));
#endif
}
#else
ObjectPins::Handle Il2cppNewHandle(void*) {
  return 0;
}
void Il2cppFreeHandle(ObjectPins::Handle) {}
#endif

}  // namespace

ObjectPins::ObjectPins() : ObjectPins(&Il2cppNewHandle, &Il2cppFreeHandle) {}

ObjectPins::ObjectPins(NewHandle newHandle, FreeHandle freeHandle) : _new(newHandle), _free(freeHandle) {}

ObjectPins::~ObjectPins() {
  ReleaseAll();
}

void ObjectPins::Pin(void const* object) {
  if (object == nullptr || _handles.contains(object)) return;
  Handle const handle = _new(const_cast<void*>(object));
  if (handle != 0) _handles.emplace(object, handle);
}

void ObjectPins::ReleaseAll() {
  for (auto const& [object, handle] : _handles) _free(handle);
  _handles.clear();
}

}  // namespace Vivify
