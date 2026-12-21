/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#if !defined(PLS_OBJECT_FACTORY_H)
#define PLS_OBJECT_FACTORY_H

#include <functional>
#include <memory>
#include <string>

#include "libutils-export.h"

namespace pls {
struct IObject;
using IObjectPtr = std::shared_ptr<IObject>;

struct IObject {
	virtual ~IObject() = default;
};
}

using pls_object_create_t = std::function<pls::IObjectPtr()>;
LIBUTILSAPI_API void pls_object_factory_add(const std::string &id, pls_object_create_t &&create);
LIBUTILSAPI_API void pls_object_factory_remove(const std::string &id);
LIBUTILSAPI_API pls::IObjectPtr pls_object_factory_create(const std::string &id);
template<typename T> std::shared_ptr<T> pls_object_factory_create(const std::string &id)
{
	return std::dynamic_pointer_cast<T>(pls_object_factory_create(id));
}

#endif // PLS_OBJECT_FACTORY_H
