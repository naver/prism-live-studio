/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef IINTERFACE_C_H
#define IINTERFACE_C_H

#include "Enums_c.h"

// clang-format off
#define PLS_PLUGIN_API_C_DECL(name) \
void (*destroyInstance)(struct name##C*)

#define __PLUGIN_API_WRAP_C_CALL(name, fn) \
template<typename Fn> struct _warp_c_call_##fn; \
template<typename Return, typename... Args> struct _warp_c_call_##fn<Return (*)(name##C*, Args...)> { \
	static Return fn(name##C* instance, Args... args) { return static_cast<name##CImpl *>(instance)->m_ptr->fn(args...); } \
}; \
template<typename... Args> struct _warp_c_call_##fn<void (*)(name##C*, Args...)> { \
	static void fn(name##C* instance, Args... args) { static_cast<name##CImpl *>(instance)->m_ptr->fn(args...); } \
};

#define __PLUGIN_API_ASSIGN_C_CALL(name, fn) \
fn = _warp_c_call_##fn<decltype(fn)>::fn;

#define PLS_PLUGIN_API_C_IMPL(name, functions) \
class name##CImpl : public name##C { \
public: \
	static name##C* createInstance(name##Ptr ptr) { return new name##CImpl(ptr); } \
private: \
	name##Ptr m_ptr;               \
	name##CImpl(name##Ptr ptr) : m_ptr(ptr) { destroyInstance = _destroyInstance; functions(__PLUGIN_API_ASSIGN_C_CALL, name); } \
	static void _destroyInstance(name##C *instance) { delete static_cast<name##CImpl *>(instance); } \
	functions(__PLUGIN_API_WRAP_C_CALL, name) \
}
// clang-format on

#endif // IINTERFACE_C_H
