/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "InstanceManager.h"
#include "PluginInterfaces.h"

LIBPRISM_API pls::InstanceManager *pls_instance_manager()
{
	static pls::InstanceManager s_instance;
	return &s_instance;
}
LIBPRISM_API void pls_register_instance(pls::IInterfacePtr instance)
{
	auto manager = pls_instance_manager();
	auto iid = instance->iid();
	manager->registerInstance(iid, instance);
	switch (iid) {
	case pls::IID::LivePlatform:
		manager->registerInstance(iid, pls_dynamic_cast<pls::ILivePlatform>(instance)->id(), instance);
		break;
	case pls::IID::LiveChannel:
		manager->registerInstance(iid, pls_dynamic_cast<pls::ILiveChannel>(instance)->platform()->id(), instance);
		break;
	case pls::IID::SideBarButton:
		manager->registerInstance(iid, pls_dynamic_cast<pls::ISideBarButton>(instance)->position(), instance);
		break;
	default:
		break;
	}
}
LIBPRISM_API void pls_unregister_instance(pls::IInterfacePtr instance)
{
	if (!instance)
		return;

	auto manager = pls_instance_manager();
	auto iid = instance->iid();
	manager->unregisterInstance(iid, instance);
	switch (iid) {
	case pls::IID::LivePlatform:
		manager->unregisterInstance(iid, pls_dynamic_cast<pls::ILivePlatform>(instance)->id(), instance);
		break;
	case pls::IID::LiveChannel:
		manager->unregisterInstance(iid, pls_dynamic_cast<pls::ILiveChannel>(instance)->platform()->id(), instance);
		break;
	case pls::IID::SideBarButton:
		manager->unregisterInstance(iid, pls_dynamic_cast<pls::ISideBarButton>(instance)->position(), instance);
		break;
	default:
		break;
	}
}
LIBPRISM_API void *pls_query_instance_by_iid(PLSIID)
{
	// The public modules expose their interfaces through the C++ instance manager.
	return nullptr;
}
