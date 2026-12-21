/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef INSTANCEMANAGER_H
#define INSTANCEMANAGER_H

#include <map>
#include <shared_mutex>

#include "Enums.h"
#include "IInterface.h"
#include "libprism-globals.h"

namespace pls {
template<typename... Keys> class Instances;
template<typename Key, typename... Keys> class Instances<Key, Keys...> {
public:
	using InstancesMap = std::map<Key, typename Instances<Keys...>::InstancesMap>;

	Instances() = default;
	~Instances() = default;

	IInterfacePtr queryInstance(const Key &key, const Keys &...keys) const
	{
		std::shared_lock locker(m_mutex);
		return _queryInstance(m_instancesMap, key, keys...);
	}
	IInterfaces queryInstances(const Key &key, const Keys &...keys) const
	{
		std::shared_lock locker(m_mutex);
		return _queryInstances(m_instancesMap, key, keys...);
	}

	void registerInstance(const Key &key, const Keys &...keys, IInterfacePtr instance)
	{
		std::unique_lock locker(m_mutex);
		_registerInstance(m_instancesMap, key, keys..., instance);
	}
	void unregisterInstance(const Key &key, const Keys &...keys, IInterfacePtr instance)
	{
		std::unique_lock locker(m_mutex);
		_unregisterInstance(m_instancesMap, key, keys..., instance);
	}

	static IInterfacePtr _queryInstance(const InstancesMap &instancesMap, const Key &key, const Keys &...keys)
	{
		if (auto iter = instancesMap.find(key); iter != instancesMap.end() && !iter->second.empty())
			return Instances<Keys...>::_queryInstance(iter->second, keys...);
		return nullptr;
	}
	static IInterfaces _queryInstances(const InstancesMap &instancesMap, const Key &key, const Keys &...keys)
	{
		if (auto iter = instancesMap.find(key); iter != instancesMap.end() && !iter->second.empty())
			return Instances<Keys...>::_queryInstances(iter->second, keys...);
		return IInterfaces();
	}

	static void _registerInstance(InstancesMap &instancesMap, const Key &key, const Keys &...keys, IInterfacePtr instance)
	{
		Instances<Keys...>::_registerInstance(instancesMap[key], keys..., instance);
	}
	static void _unregisterInstance(InstancesMap &instancesMap, const Key &key, const Keys &...keys, IInterfacePtr instance)
	{
		Instances<Keys...>::_unregisterInstance(instancesMap[key], keys..., instance);
	}

private:
	mutable std::shared_mutex m_mutex;
	InstancesMap m_instancesMap;
};
template<typename Key> class Instances<Key> {
public:
	using InstancesMap = std::map<Key, IInterfaces>;

	Instances() = default;
	~Instances() = default;

	IInterfacePtr queryInstance(const Key &key) const
	{
		std::shared_lock locker(m_mutex);
		return _queryInstance(m_instancesMap, key);
	}
	IInterfaces queryInstances(const Key &key) const
	{
		std::shared_lock locker(m_mutex);
		return _queryInstances(m_instancesMap, key);
	}

	void registerInstance(const Key &key, IInterfacePtr instance)
	{
		std::unique_lock locker(m_mutex);
		_registerInstance(m_instancesMap, key, instance);
	}
	void unregisterInstance(const Key &key, IInterfacePtr instance)
	{
		std::unique_lock locker(m_mutex);
		_unregisterInstance(m_instancesMap, key, instance);
	}

	static IInterfacePtr _queryInstance(const InstancesMap &instancesMap, const Key &key)
	{
		if (auto iter = instancesMap.find(key); (iter != instancesMap.end()) && !iter->second.empty())
			return iter->second.front();
		return nullptr;
	}
	static IInterfaces _queryInstances(const InstancesMap &instancesMap, const Key &key)
	{
		if (auto iter = instancesMap.find(key); iter != instancesMap.end())
			return iter->second;
		return IInterfaces();
	}

	static void _registerInstance(InstancesMap &instancesMap, const Key &key, IInterfacePtr instance)
	{
		if (auto &instances = instancesMap[key]; !instances.contains(instance))
			instances.append(instance);
	}
	static void _unregisterInstance(InstancesMap &instancesMap, const Key &key, IInterfacePtr instance)
	{
		if (auto iter = instancesMap.find(key); iter == instancesMap.end())
			return;
		else if (auto &instances = iter->second; !instances.empty())
			instances.removeOne(instance);
		else
			instancesMap.erase(iter);
	}

private:
	mutable std::shared_mutex m_mutex;
	InstancesMap m_instancesMap;
};

class InstanceManager : public Instances<IID>, public Instances<IID, PlatformId>, public Instances<IID, SideBarButtonPosition> {
public:
	InstanceManager() = default;
	~InstanceManager() = default;

#define _MANAGER_USING_INSTANCES(...)                   \
	using Instances<__VA_ARGS__>::queryInstance;    \
	using Instances<__VA_ARGS__>::queryInstances;   \
	using Instances<__VA_ARGS__>::registerInstance; \
	using Instances<__VA_ARGS__>::unregisterInstance

	_MANAGER_USING_INSTANCES(IID);
	_MANAGER_USING_INSTANCES(IID, PlatformId);
	_MANAGER_USING_INSTANCES(IID, SideBarButtonPosition);

#undef _MANAGER_USING_INSTANCES
};
}

LIBPRISM_API pls::InstanceManager *pls_instance_manager();
LIBPRISM_API void pls_register_instance(pls::IInterfacePtr instance);
LIBPRISM_API void pls_unregister_instance(pls::IInterfacePtr instance);
LIBPRISM_API void *pls_query_instance_by_iid(PLSIID iid);

template<typename IIF, typename... Keys> std::shared_ptr<IIF> pls_query_instance(Keys &&...keys)
{
	return pls_dynamic_cast<IIF>(pls_instance_manager()->queryInstance(std::forward<Keys>(keys)...));
}
template<typename IIF, typename... Keys> QList<std::shared_ptr<IIF>> pls_query_instances(Keys &&...keys)
{
	return pls_dynamic_cast<IIF>(pls_instance_manager()->queryInstances(std::forward<Keys>(keys)...));
}

#endif // INSTANCEMANAGER_H
