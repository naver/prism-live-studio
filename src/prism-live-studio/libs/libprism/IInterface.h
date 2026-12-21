/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef IINTERFACE_H
#define IINTERFACE_H

#include <qlist.h>

#include "Enums.h"
#include "IInterface_c.h"

// clang-format off
#define ENABLE_SHARED_FROM_THIS(type)  \
public: \
	std::shared_ptr<type> shared_from_this() \
		{ return pls_dynamic_cast<type>(pls::IInterface::shared_from_this()); } \
	std::shared_ptr<const type> shared_from_this() const \
		{ return pls_dynamic_cast<const type>(pls::IInterface::shared_from_this()); } \
	std::weak_ptr<type> weak_from_this() noexcept                                     \
		{ return pls_weak_lock<type>(pls::IInterface::weak_from_this()); } \
	std::weak_ptr<const type> weak_from_this() const noexcept \
		{ return pls_weak_lock<const type>(pls::IInterface::weak_from_this()); }
// clang-format on

namespace pls {
struct IInterface;
using IInterfacePtr = std::shared_ptr<IInterface>;
using IInterfaces = QList<IInterfacePtr>;

struct IInterface : public std::enable_shared_from_this<IInterface> {
	virtual ~IInterface() = default;

	virtual IID iid() const = 0;
};
}

template<typename IIF, typename IIFBase> std::shared_ptr<IIF> pls_dynamic_cast(std::shared_ptr<IIFBase> base)
{
	return std::dynamic_pointer_cast<IIF>(base);
}
template<typename IIF, typename IIFBase> QList<std::shared_ptr<IIF>> pls_dynamic_cast(const QList<std::shared_ptr<IIFBase>> &bases)
{
	QList<std::shared_ptr<IIF>> deriveds;
	for (const auto &base : bases)
		deriveds.append(pls_dynamic_cast<IIF>(base));
	return deriveds;
}
template<typename IIF, typename IIFBase> std::shared_ptr<IIF> pls_weak_lock(std::weak_ptr<IIFBase> wptr)
{
	if (auto ptr = wptr.lock(); ptr)
		return pls_dynamic_cast<IIF>(ptr);
	return nullptr;
}

#endif // IINTERFACE_H
