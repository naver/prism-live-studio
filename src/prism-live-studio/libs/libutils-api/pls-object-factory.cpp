/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-object-factory.h"

#include <shared_mutex>
#include <unordered_map>

namespace {
class ObjectFactory {
	std::shared_mutex m_mutex;
	std::unordered_map<std::string, pls_object_create_t> m_creates;

public:
	static ObjectFactory *instance()
	{
		static ObjectFactory s_instance;
		return &s_instance;
	}

public:
	void add(const std::string &id, pls_object_create_t &&create)
	{
		std::unique_lock lock(m_mutex);
		m_creates[id] = std::move(create);
	}
	void remove(const std::string &id)
	{
		std::unique_lock lock(m_mutex);
		m_creates.erase(id);
	}
	pls_object_create_t get(const std::string &id)
	{
		std::shared_lock lock(m_mutex);
		if (auto iter = m_creates.find(id); iter != m_creates.end())
			return iter->second;
		return nullptr;
	}
	pls::IObjectPtr create(const std::string &id)
	{
		if (pls_object_create_t create = get(id); create)
			return create();
		return nullptr;
	}
};
}

LIBUTILSAPI_API void pls_object_factory_add(const std::string &id, std::function<pls::IObjectPtr()> &&create)
{
	ObjectFactory::instance()->add(id, std::move(create));
}
LIBUTILSAPI_API void pls_object_factory_remove(const std::string &id)
{
	ObjectFactory::instance()->remove(id);
}
LIBUTILSAPI_API pls::IObjectPtr pls_object_factory_create(const std::string &id)
{
	return ObjectFactory::instance()->create(id);
}
