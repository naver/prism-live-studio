/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDualOutputSceneCollectionGuard.h"

#include <atomic>
#include <array>
#include <cstring>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <detours.h>
#include <tlhelp32.h>
#endif

#include <liblog.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>

#include <qapplication.h>
#include <qaction.h>
#include <qdialog.h>
#include <qevent.h>
#include <qmenu.h>
#include <qmenubar.h>
#include <qtimer.h>

namespace {
constexpr const char *DUAL_OUTPUT_MODULE = "DualOutput";
constexpr const char *API_PROXY_PROPERTY = "prism_dual_output_scene_collection_api_proxy";
constexpr const char *API_PROXY_INSTALLED_PROPERTY = "prism_dual_output_scene_collection_api_proxy_installed";
constexpr const char *SCENE_COLLECTION_NAME_PROPERTY = "collection_name";
constexpr const char *SCENE_COLLECTION_FILE_NAME_PROPERTY = "file_name";
constexpr const char *HOTKEY_GUARD_HOOK_INSTALLED_PROPERTY = "prism_dual_output_hotkey_guard_hook_installed";
constexpr size_t OUTPUT_START_API_EXPORT_COUNT = 4;
constexpr size_t ROUTED_HOTKEY_HOOK_INDEX = OUTPUT_START_API_EXPORT_COUNT;
constexpr size_t OBS_OUTPUT_START_HOOK_INDEX = ROUTED_HOTKEY_HOOK_INDEX + 1;
constexpr size_t OUTPUT_START_HOOK_COUNT = OBS_OUTPUT_START_HOOK_INDEX + 1;
constexpr size_t FRONTEND_OUTPUT_COUNT = 4;
constexpr std::array OUTPUT_START_HOTKEY_NAMES = {
	"OBSBasic.StartStreaming",
	"OBSBasic.StartRecording",
	"OBSBasic.StartReplayBuffer",
	"OBSBasic.StartVirtualCam",
};
constexpr size_t OUTPUT_START_HOTKEY_COUNT = OUTPUT_START_HOTKEY_NAMES.size();

#ifdef _WIN32
using AddSceneCollectionFunction = bool (*)(const char *name);
using FrontendStartFunction = void (*)();
using RoutedHotkeyCallbackFunction = void (*)(obs_hotkey_id id, bool pressed);
using OutputStartFunction = bool (*)(obs_output_t *output);
using FrontendOutputGetter = obs_output_t *(*)();
constexpr std::array<FrontendOutputGetter, FRONTEND_OUTPUT_COUNT> FRONTEND_OUTPUT_GETTERS = {
	&obs_frontend_get_streaming_output,
	&obs_frontend_get_recording_output,
	&obs_frontend_get_replay_buffer_output,
	&obs_frontend_get_virtualcam_output,
};
std::atomic<AddSceneCollectionFunction> g_originalAddSceneCollection{nullptr};
std::atomic<FrontendStartFunction> g_originalStreamingStart{nullptr};
std::atomic<FrontendStartFunction> g_originalRecordingStart{nullptr};
std::atomic<FrontendStartFunction> g_originalReplayBufferStart{nullptr};
std::atomic<FrontendStartFunction> g_originalVirtualCamStart{nullptr};
std::atomic<RoutedHotkeyCallbackFunction> g_originalRoutedHotkeyCallback{nullptr};
std::atomic<OutputStartFunction> g_originalOutputStart{nullptr};
std::array<std::atomic<obs_hotkey_id>, OUTPUT_START_HOTKEY_COUNT> g_outputStartHotkeyIds;
std::array<std::atomic<obs_output_t *>, FRONTEND_OUTPUT_COUNT> g_frontendOutputTargets{};
struct OutputStartHotkeyIdInitializer {
	OutputStartHotkeyIdInitializer()
	{
		for (auto &id : g_outputStartHotkeyIds)
			id.store(OBS_INVALID_HOTKEY_ID, std::memory_order_relaxed);
	}
} g_outputStartHotkeyIdInitializer;
QPointer<PLSDualOutputSceneCollectionGuard> g_sceneCollectionApiGuard;
std::atomic_bool g_sceneCollectionApiGuardActive{false};
std::atomic_bool g_sceneCollectionApiProcessExiting{false};
std::atomic_bool g_sceneCollectionApiDispatchFailureLogged{false};
std::atomic_bool g_outputStartApiHooksInstalled{false};
std::atomic_bool g_outputStartApiCallsBlocked{false};
std::atomic_bool g_outputStartApiBlockLogged{false};

void logBlockedOutputStartApi(const char *apiName)
{
	bool expected = false;
	if (g_outputStartApiBlockLogged.compare_exchange_strong(expected, true, std::memory_order_relaxed))
		PLS_INFO(DUAL_OUTPUT_MODULE, "Blocked %s while a Dual Output scene collection dialog is active", apiName);
}

bool cacheFrontendOutputTargets()
{
	std::array<obs_output_t *, FRONTEND_OUTPUT_COUNT> outputs{};
	bool foundOutput = false;
	for (size_t i = 0; i < FRONTEND_OUTPUT_GETTERS.size(); ++i) {
		outputs[i] = FRONTEND_OUTPUT_GETTERS[i]();
		foundOutput = foundOutput || outputs[i] != nullptr;
	}
	if (!foundOutput) {
		for (obs_output_t *output : outputs) {
			if (output)
				obs_output_release(output);
		}
		return false;
	}
	for (size_t i = 0; i < outputs.size(); ++i)
		g_frontendOutputTargets[i].store(outputs[i], std::memory_order_release);
	return true;
}

void releaseFrontendOutputTargets()
{
	for (auto &target : g_frontendOutputTargets) {
		if (obs_output_t *output = target.exchange(nullptr, std::memory_order_acq_rel))
			obs_output_release(output);
	}
}

void callFrontendStart(FrontendStartFunction original, const char *apiName)
{
	if (g_outputStartApiCallsBlocked.load(std::memory_order_acquire)) {
		logBlockedOutputStartApi(apiName);
		return;
	}
	if (original)
		original();
}

void hookedStreamingStart()
{
	callFrontendStart(g_originalStreamingStart.load(std::memory_order_acquire), "obs_frontend_streaming_start");
}

void hookedRecordingStart()
{
	callFrontendStart(g_originalRecordingStart.load(std::memory_order_acquire), "obs_frontend_recording_start");
}

void hookedReplayBufferStart()
{
	callFrontendStart(g_originalReplayBufferStart.load(std::memory_order_acquire), "obs_frontend_replay_buffer_start");
}

void hookedVirtualCamStart()
{
	callFrontendStart(g_originalVirtualCamStart.load(std::memory_order_acquire), "obs_frontend_start_virtualcam");
}

void hookedRoutedHotkeyCallback(obs_hotkey_id id, bool pressed)
{
	if (g_outputStartApiCallsBlocked.load(std::memory_order_acquire)) {
		for (const auto &hotkeyId : g_outputStartHotkeyIds) {
			if (id == hotkeyId.load(std::memory_order_acquire)) {
				logBlockedOutputStartApi("obs_hotkey_trigger_routed_callback");
				return;
			}
		}
	}
	if (auto original = g_originalRoutedHotkeyCallback.load(std::memory_order_acquire))
		original(id, pressed);
}

bool hookedOutputStart(obs_output_t *output)
{
	if (g_outputStartApiCallsBlocked.load(std::memory_order_acquire)) {
		for (const auto &frontendOutput : g_frontendOutputTargets) {
			if (output == frontendOutput.load(std::memory_order_acquire)) {
				logBlockedOutputStartApi("obs_output_start");
				return false;
			}
		}
	}
	if (auto original = g_originalOutputStart.load(std::memory_order_acquire))
		return original(output);
	return false;
}

bool hookedAddSceneCollection(const char *name)
{
	const auto original = g_originalAddSceneCollection.load(std::memory_order_acquire);
	if (!original)
		return false;
	if (g_sceneCollectionApiProcessExiting.load(std::memory_order_acquire))
		return false;

	bool checked = false;
	bool result = false;
	pls_sync_call_mt([&checked, &result, original, name]() {
		checked = true;
		if (g_sceneCollectionApiProcessExiting.load(std::memory_order_acquire))
			return;
		if (g_sceneCollectionApiGuardActive.load(std::memory_order_acquire) && g_sceneCollectionApiGuard &&
		    g_sceneCollectionApiGuard->blockSceneCollectionRequest())
			return;
		result = original(name);
	});
	if (!checked) {
		bool expected = false;
		if (g_sceneCollectionApiDispatchFailureLogged.compare_exchange_strong(expected, true, std::memory_order_relaxed))
			PLS_WARN(DUAL_OUTPUT_MODULE, "Scene Collection API hook could not dispatch the request to the main thread");
		return false;
	}
	return result;
}

LONG enrollDetourThreads(std::vector<HANDLE> &updatedThreads)
{
	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return static_cast<LONG>(GetLastError());

	LONG status = DetourUpdateThread(GetCurrentThread());
	if (status == NO_ERROR) {
		THREADENTRY32 threadEntry{};
		threadEntry.dwSize = sizeof(threadEntry);
		const DWORD processId = GetCurrentProcessId();
		const DWORD currentThreadId = GetCurrentThreadId();
		// Enroll every extant process thread so Detours can adjust its instruction pointer at commit.
		if (!Thread32First(snapshot, &threadEntry)) {
			status = static_cast<LONG>(GetLastError());
		} else {
			do {
				if (threadEntry.th32OwnerProcessID != processId || threadEntry.th32ThreadID == currentThreadId)
					continue;

				HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE,
								   threadEntry.th32ThreadID);
				if (!thread) {
					const DWORD error = GetLastError();
					if (error == ERROR_INVALID_PARAMETER)
						continue;
					status = static_cast<LONG>(error);
					break;
				}
				updatedThreads.push_back(thread);
				status = DetourUpdateThread(thread);
			} while (status == NO_ERROR && Thread32Next(snapshot, &threadEntry));

			if (status == NO_ERROR) {
				const DWORD error = GetLastError();
				if (error != ERROR_NO_MORE_FILES)
					status = static_cast<LONG>(error);
			}
		}
	}
	CloseHandle(snapshot);
	return status;
}

LONG attachSceneCollectionApiDetour(PVOID targetAddress)
{
	LONG status = DetourTransactionBegin();
	if (status != NO_ERROR)
		return status;

	PVOID detoursTarget = targetAddress;
	PDETOUR_TRAMPOLINE realTrampoline = nullptr;
	std::vector<HANDLE> updatedThreads;
	status = enrollDetourThreads(updatedThreads);
	if (status == NO_ERROR) {
		status = DetourAttachEx(&detoursTarget, reinterpret_cast<PVOID>(&hookedAddSceneCollection), &realTrampoline, nullptr, nullptr);
		if (status == NO_ERROR && realTrampoline) {
			// Publish the trampoline before commit makes the detour reachable by callers.
			g_originalAddSceneCollection.store(reinterpret_cast<AddSceneCollectionFunction>(realTrampoline), std::memory_order_release);
		} else if (status == NO_ERROR) {
			status = ERROR_INVALID_DATA;
		}
	}
	if (status == NO_ERROR)
		status = DetourTransactionCommit();
	if (status != NO_ERROR) {
		DetourTransactionAbort();
		g_originalAddSceneCollection.store(nullptr, std::memory_order_release);
	}
	for (HANDLE thread : updatedThreads)
		CloseHandle(thread);
	return status;
}

LONG attachOutputStartApiDetours(const std::array<PVOID, OUTPUT_START_HOOK_COUNT> &targetAddresses)
{
	if (!targetAddresses[ROUTED_HOTKEY_HOOK_INDEX] || !targetAddresses[OBS_OUTPUT_START_HOOK_INDEX])
		return ERROR_PROC_NOT_FOUND;

	LONG status = DetourTransactionBegin();
	if (status != NO_ERROR)
		return status;

	const std::array<PVOID, OUTPUT_START_HOOK_COUNT> detours = {
		reinterpret_cast<PVOID>(&hookedStreamingStart),
		reinterpret_cast<PVOID>(&hookedRecordingStart),
		reinterpret_cast<PVOID>(&hookedReplayBufferStart),
		reinterpret_cast<PVOID>(&hookedVirtualCamStart),
		reinterpret_cast<PVOID>(&hookedRoutedHotkeyCallback),
		reinterpret_cast<PVOID>(&hookedOutputStart),
	};
	std::array<PDETOUR_TRAMPOLINE, OUTPUT_START_HOOK_COUNT> trampolines{};
	std::vector<HANDLE> updatedThreads;
	status = enrollDetourThreads(updatedThreads);
	size_t attachedCount = 0;
	for (size_t i = 0; status == NO_ERROR && i < targetAddresses.size(); ++i) {
		if (!targetAddresses[i])
			continue;

		PVOID target = targetAddresses[i];
		status = DetourAttachEx(&target, detours[i], &trampolines[i], nullptr, nullptr);
		if (status == NO_ERROR && !trampolines[i])
			status = ERROR_INVALID_DATA;
		if (status == NO_ERROR)
			++attachedCount;
	}
	if (status == NO_ERROR && attachedCount == 0)
		status = ERROR_PROC_NOT_FOUND;

	if (status == NO_ERROR) {
		// Publish the trampolines before commit makes the detours reachable by callers.
		if (trampolines[0])
			g_originalStreamingStart.store(reinterpret_cast<FrontendStartFunction>(trampolines[0]), std::memory_order_release);
		if (trampolines[1])
			g_originalRecordingStart.store(reinterpret_cast<FrontendStartFunction>(trampolines[1]), std::memory_order_release);
		if (trampolines[2])
			g_originalReplayBufferStart.store(reinterpret_cast<FrontendStartFunction>(trampolines[2]), std::memory_order_release);
		if (trampolines[3])
			g_originalVirtualCamStart.store(reinterpret_cast<FrontendStartFunction>(trampolines[3]), std::memory_order_release);
		if (trampolines[ROUTED_HOTKEY_HOOK_INDEX])
			g_originalRoutedHotkeyCallback.store(
				reinterpret_cast<RoutedHotkeyCallbackFunction>(trampolines[ROUTED_HOTKEY_HOOK_INDEX]),
							     std::memory_order_release);
		if (trampolines[OBS_OUTPUT_START_HOOK_INDEX])
			g_originalOutputStart.store(reinterpret_cast<OutputStartFunction>(trampolines[OBS_OUTPUT_START_HOOK_INDEX]),
						    std::memory_order_release);
		status = DetourTransactionCommit();
	}
	if (status != NO_ERROR) {
		DetourTransactionAbort();
		g_originalStreamingStart.store(nullptr, std::memory_order_release);
		g_originalRecordingStart.store(nullptr, std::memory_order_release);
		g_originalReplayBufferStart.store(nullptr, std::memory_order_release);
		g_originalVirtualCamStart.store(nullptr, std::memory_order_release);
		g_originalRoutedHotkeyCallback.store(nullptr, std::memory_order_release);
		g_originalOutputStart.store(nullptr, std::memory_order_release);
	}
	for (HANDLE thread : updatedThreads)
		CloseHandle(thread);
	return status;
}

LONG pinHookModule();

void installOutputStartApiHooks()
{
	if (g_outputStartApiHooksInstalled.load(std::memory_order_acquire))
		return;

	HMODULE apiModule = GetModuleHandleW(L"obs-frontend-api.dll");
	const char *exportNames[] = {
		"obs_frontend_streaming_start",
		"obs_frontend_recording_start",
		"obs_frontend_replay_buffer_start",
		"obs_frontend_start_virtualcam",
	};
	std::array<PVOID, OUTPUT_START_HOOK_COUNT> targets{};
	size_t resolvedCount = 0;
	for (size_t i = 0; i < OUTPUT_START_API_EXPORT_COUNT; ++i) {
		FARPROC address = apiModule ? GetProcAddress(apiModule, exportNames[i]) : nullptr;
		PVOID targetAddress = reinterpret_cast<PVOID>(address);
		if (!targetAddress) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "Cannot install output-start API hooks: failed to resolve %s", exportNames[i]);
			continue;
		}
		targets[i] = targetAddress;
		++resolvedCount;
	}
	// Hook the real libobs exports, not the plugin-local import thunks generated
	// when taking the address of these APIs in RelWithDebInfo builds.
	HMODULE obsModule = GetModuleHandleW(L"obs.dll");
	const auto resolveObsTarget = [obsModule](const char *name) -> PVOID {
		FARPROC address = obsModule ? GetProcAddress(obsModule, name) : nullptr;
		if (!address)
			PLS_WARN(DUAL_OUTPUT_MODULE, "Cannot install output-start API hooks: failed to resolve %s from obs.dll", name);
		return reinterpret_cast<PVOID>(address);
	};
	targets[ROUTED_HOTKEY_HOOK_INDEX] = resolveObsTarget("obs_hotkey_trigger_routed_callback");
	targets[OBS_OUTPUT_START_HOOK_INDEX] = resolveObsTarget("obs_output_start");
	const size_t obsTargetCount = static_cast<size_t>(targets[ROUTED_HOTKEY_HOOK_INDEX] != nullptr) +
				      static_cast<size_t>(targets[OBS_OUTPUT_START_HOOK_INDEX] != nullptr);
	if (resolvedCount != OUTPUT_START_API_EXPORT_COUNT)
		PLS_WARN(DUAL_OUTPUT_MODULE, "Output-start frontend API hooks resolved %llu of %llu targets; missing frontend API hooks are skipped",
			 static_cast<unsigned long long>(resolvedCount),
			 static_cast<unsigned long long>(OUTPUT_START_API_EXPORT_COUNT));
	if (obsTargetCount != 2)
		PLS_ERROR(DUAL_OUTPUT_MODULE,
			  "Required obs.dll output-start hook targets resolved %llu/2; the output-start hook set cannot be installed",
			  static_cast<unsigned long long>(obsTargetCount));

	LONG status = pinHookModule();
	if (status == NO_ERROR)
		status = attachOutputStartApiDetours(targets);
	if (status != NO_ERROR) {
		PLS_ERROR(DUAL_OUTPUT_MODULE,
			  "Output-start API hooks were not installed (status=%ld, frontend targets=%llu/%llu, obs.dll targets=%llu/2)",
			  status, static_cast<unsigned long long>(resolvedCount),
			  static_cast<unsigned long long>(OUTPUT_START_API_EXPORT_COUNT),
			  static_cast<unsigned long long>(obsTargetCount));
		return;
	}
	g_outputStartApiHooksInstalled.store(true, std::memory_order_release);
}
LONG pinHookModule()
{
	HMODULE module = nullptr;
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				reinterpret_cast<LPCWSTR>(&hookedAddSceneCollection), &module))
		return NO_ERROR;
	return static_cast<LONG>(GetLastError());
}
#endif

bool isStaticSceneCollectionAction(const QAction *action)
{
	const QString name = action->objectName();
	// Renaming is blocked while output is active to keep all scene collection
	// changes behind the same guard.
	return name == QStringLiteral("actionNewSceneCollection") || name == QStringLiteral("actionDupSceneCollection") || name == QStringLiteral("actionImportSceneCollection") ||
	       name == QStringLiteral("actionRemoveSceneCollection") || name == QStringLiteral("actionRenameSceneCollection");
}

size_t outputStartHotkeyIndex(const char *name)
{
	if (!name)
		return OUTPUT_START_HOTKEY_NAMES.size();

	for (size_t i = 0; i < OUTPUT_START_HOTKEY_NAMES.size(); ++i) {
		if (std::strcmp(name, OUTPUT_START_HOTKEY_NAMES[i]) == 0)
			return i;
	}
	return OUTPUT_START_HOTKEY_NAMES.size();
}

struct OutputStartHotkeyIds {
	std::vector<obs_hotkey_id> all;
	std::array<obs_hotkey_id, OUTPUT_START_HOTKEY_COUNT> output;

	OutputStartHotkeyIds() { output.fill(OBS_INVALID_HOTKEY_ID); }
};

bool collectOutputStartHotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey)
{
	const size_t index = outputStartHotkeyIndex(obs_hotkey_get_name(hotkey));
	if (index == OUTPUT_START_HOTKEY_NAMES.size())
		return true;

	auto *hotkeyIds = static_cast<OutputStartHotkeyIds *>(data);
	hotkeyIds->all.push_back(id);
	hotkeyIds->output[index] = id;
	return true;
}
}

void PLSDualOutputSceneCollectionGuard::installAddSceneCollectionHook()
{
#ifdef _WIN32
	installOutputStartApiHooks();
	if (g_originalAddSceneCollection.load(std::memory_order_acquire))
		return;

	HMODULE apiModule = GetModuleHandleW(L"obs-frontend-api.dll");
	FARPROC exportAddress = apiModule ? GetProcAddress(apiModule, "obs_frontend_add_scene_collection") : nullptr;
	const char *failureStage = nullptr;
	LONG failureCode = NO_ERROR;
	if (!exportAddress) {
		failureStage = "resolve frontend API export";
		failureCode = ERROR_PROC_NOT_FOUND;
	} else {
		failureCode = pinHookModule();
		if (failureCode != NO_ERROR) {
			failureStage = "pin hook module";
		} else {
			failureCode = attachSceneCollectionApiDetour(reinterpret_cast<PVOID>(exportAddress));
			if (failureCode != NO_ERROR)
				failureStage = "attach detour";
		}
	}
	if (failureStage) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "Cannot install scene collection API hook: %s failed with error %ld", failureStage, failureCode);
	}
#endif
}

PLSDualOutputSceneCollectionGuard::PLSDualOutputSceneCollectionGuard(QMenu *menu, ShouldBlock shouldBlock,
								   ShouldSuspendOutputHotkeys shouldSuspendOutputHotkeys, BlockedHandler blockedHandler)
	: QObject(nullptr), m_shouldBlock(std::move(shouldBlock)), m_shouldSuspendOutputHotkeys(std::move(shouldSuspendOutputHotkeys)),
	  m_blockedHandler(std::move(blockedHandler))
{
#ifdef _WIN32
	g_sceneCollectionApiGuard = this;
#endif
	attachMenu(menu);
#ifdef _WIN32
	g_sceneCollectionApiGuardActive.store(true, std::memory_order_release);
#endif
}

void PLSDualOutputSceneCollectionGuard::watchForMenu(QWidget *mainWindow)
{
	if (!mainWindow || m_menu)
		return;

	if (m_mainWindow != mainWindow) {
		stopWatchingForMenu();
		m_mainWindow = mainWindow;
		m_mainWindow->installEventFilter(this);
	}

	auto *menuBar = mainWindow->findChild<QMenuBar *>();
	if (menuBar && m_menuBar != menuBar) {
		if (m_menuBar)
			m_menuBar->removeEventFilter(this);
		m_menuBar = menuBar;
		m_menuBar->installEventFilter(this);
	}

	if (auto *menu = mainWindow->findChild<QMenu *>("sceneCollectionMenu"))
		attachMenu(menu);
}

void PLSDualOutputSceneCollectionGuard::attachMenu(QMenu *menu)
{
	if (!menu || m_menu)
		return;

	m_menu = menu;
	cacheOutputStartHotkeyIds();
	m_menu->installEventFilter(this);
	for (QAction *action : m_menu->actions())
		installSceneCollectionActionHook(action);
	installApiProxies();
	stopWatchingForMenu();
}

void PLSDualOutputSceneCollectionGuard::stopWatchingForMenu()
{
	if (m_mainWindow)
		m_mainWindow->removeEventFilter(this);
	if (m_menuBar)
		m_menuBar->removeEventFilter(this);
	m_mainWindow = nullptr;
	m_menuBar = nullptr;
}

void PLSDualOutputSceneCollectionGuard::ensureAddSceneCollectionHookInstalled()
{
	installAddSceneCollectionHook();
}

PLSDualOutputSceneCollectionGuard::~PLSDualOutputSceneCollectionGuard()
{
#ifdef _WIN32
	g_sceneCollectionApiGuardActive.store(false, std::memory_order_release);
	if (g_sceneCollectionApiGuard == this)
		g_sceneCollectionApiGuard = nullptr;
#endif
	stopWatchingForMenu();
	if (m_menu)
		m_menu->removeEventFilter(this);
	restoreOutputStartHotkeys();
	if (m_menu) {
		for (QAction *action : m_menu->actions()) {
			if (action && action->property(HOTKEY_GUARD_HOOK_INSTALLED_PROPERTY).toBool())
				action->setProperty(HOTKEY_GUARD_HOOK_INSTALLED_PROPERTY, false);
		}
	}

	for (const ApiProxyBinding &binding : m_apiProxyBindings) {
		if (binding.guardedAction)
			binding.guardedAction->setProperty(API_PROXY_INSTALLED_PROPERTY, false);
	}

	while (!m_apiProxyBindings.isEmpty()) {
		QPointer<QAction> proxy = m_apiProxyBindings.takeLast().proxy;
		delete proxy.data();
	}
}

bool PLSDualOutputSceneCollectionGuard::isOutputStartBlocked()
{
#ifdef _WIN32
	return g_outputStartApiCallsBlocked.load(std::memory_order_acquire);
#else
	return false;
#endif
}

void PLSDualOutputSceneCollectionGuard::stopHookDispatchForProcessExit()
{
#ifdef _WIN32
	g_sceneCollectionApiProcessExiting.store(true, std::memory_order_release);
#endif
	deactivateHookDispatch();
}

void PLSDualOutputSceneCollectionGuard::deactivateHookDispatch()
{
#ifdef _WIN32
	g_sceneCollectionApiGuardActive.store(false, std::memory_order_release);
#endif
}

bool PLSDualOutputSceneCollectionGuard::eventFilter(QObject *watched, QEvent *event)
{
	const QEvent::Type eventType = event->type();
	if (m_outputStartHotkeysSuspended &&
	    (eventType == QEvent::Hide || eventType == QEvent::Close || eventType == QEvent::Destroy)) {
		auto *widget = qobject_cast<QWidget *>(watched);
		if (widget && widget->isWindow() &&
		    (widget->isModal() || qobject_cast<QDialog *>(widget) || widget == QApplication::activeModalWidget()))
			scheduleOutputStartHotkeyRestore();
	}

	if ((watched == m_mainWindow || watched == m_menuBar) && event->type() == QEvent::ChildAdded) {
		if (!m_menuLookupScheduled) {
			m_menuLookupScheduled = true;
			// ChildAdded is sent before the new menu has finished construction.
			QTimer::singleShot(0, this, [this]() {
				m_menuLookupScheduled = false;
				if (m_mainWindow)
					watchForMenu(m_mainWindow.data());
			});
		}
		return QObject::eventFilter(watched, event);
	}

	auto *menu = qobject_cast<QMenu *>(watched);
	if (!menu)
		return QObject::eventFilter(watched, event);

	if (event->type() == QEvent::ActionAdded) {
		auto *actionEvent = static_cast<QActionEvent *>(event);
		installSceneCollectionActionHook(actionEvent->action());
		installApiProxy(actionEvent->action());
	} else if (event->type() == QEvent::ActionRemoved) {
		auto *actionEvent = static_cast<QActionEvent *>(event);
		removeApiProxyFor(actionEvent->action());
	} else if (event->type() == QEvent::MouseButtonRelease) {
		QAction *action = menu->activeAction();
		if (checkAndBlock(action, BlockRequestSource::UserAction))
			return true;
		if (!suspendOutputStartHotkeys(action))
			return true;
	} else if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
		auto *keyEvent = static_cast<QKeyEvent *>(event);
		if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Space) {
			QAction *action = menu->activeAction();
			if (checkAndBlock(action, BlockRequestSource::UserAction))
				return true;
			if (!suspendOutputStartHotkeys(action))
				return true;
		}
	}

	return QObject::eventFilter(watched, event);
}

void PLSDualOutputSceneCollectionGuard::installSceneCollectionActionHook(QAction *action)
{
	if (!action || !isStaticSceneCollectionAction(action) || action->property(HOTKEY_GUARD_HOOK_INSTALLED_PROPERTY).toBool())
		return;

	action->setProperty(HOTKEY_GUARD_HOOK_INSTALLED_PROPERTY, true);
	connect(action, &QAction::triggered, this, [this]() { scheduleOutputStartHotkeyRestore(); });
}

void PLSDualOutputSceneCollectionGuard::cacheOutputStartHotkeyIds()
{
	OutputStartHotkeyIds hotkeyIds;
	obs_enum_hotkeys(collectOutputStartHotkey, &hotkeyIds);
	m_registeredOutputStartHotkeyIds = std::move(hotkeyIds.all);
	size_t registeredOutputHotkeyCount = 0;
	for (size_t i = 0; i < hotkeyIds.output.size(); ++i) {
		if (hotkeyIds.output[i] == OBS_INVALID_HOTKEY_ID) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "OBS output-start hotkey is not registered: %s", OUTPUT_START_HOTKEY_NAMES[i]);
		} else {
			++registeredOutputHotkeyCount;
		}
#ifdef _WIN32
		g_outputStartHotkeyIds[i].store(hotkeyIds.output[i], std::memory_order_release);
#endif
	}
	m_outputStartHotkeyIdsCached = registeredOutputHotkeyCount == OUTPUT_START_HOTKEY_COUNT;
	PLS_INFO(DUAL_OUTPUT_MODULE, "Cached %llu/%llu OBS output-start hotkey IDs before scene collection actions",
		 static_cast<unsigned long long>(registeredOutputHotkeyCount),
		 static_cast<unsigned long long>(OUTPUT_START_HOTKEY_COUNT));
}

bool PLSDualOutputSceneCollectionGuard::suspendOutputStartHotkeys(QAction *action)
{
	if (m_outputStartHotkeysSuspended || !action || !isStaticSceneCollectionAction(action) || !m_shouldSuspendOutputHotkeys ||
	    !m_shouldSuspendOutputHotkeys())
		return true;

	if (!m_outputStartHotkeyIdsCached)
		cacheOutputStartHotkeyIds();
	if (m_shouldBlock && m_shouldBlock()) {
		if (m_blockedHandler)
			m_blockedHandler();
		return false;
	}

#ifdef _WIN32
	if (!cacheFrontendOutputTargets()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "No frontend output targets are available; opening scene collection dialog without output pointer matching");
	}
#endif

	m_outputStartHotkeysSuspended = true;
#ifdef _WIN32
	// The callback IDs were cached when the scene collection menu was attached,
	// so both frontend API and routed-hotkey hooks can block immediately.
	g_outputStartApiBlockLogged.store(false, std::memory_order_relaxed);
	g_outputStartApiCallsBlocked.store(true, std::memory_order_release);
	if (!g_outputStartApiHooksInstalled.load(std::memory_order_acquire))
		PLS_ERROR(DUAL_OUTPUT_MODULE, "Output-start API hooks are not installed while scene collection actions are being guarded; API-based starts may bypass interception");
#endif
	qApp->installEventFilter(this);

	if (m_registeredOutputStartHotkeyIds.empty()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "No OBS output-start hotkeys are registered; no hotkey bindings were suspended");
	}

	for (obs_hotkey_id id : m_registeredOutputStartHotkeyIds) {
		obs_data_array_t *bindings = obs_hotkey_save(id);
		if (!bindings) {
			for (const HotkeyBindingSnapshot &snapshot : m_outputStartHotkeyBindings)
				obs_data_array_release(snapshot.bindings);
			m_outputStartHotkeyBindings.clear();
			PLS_WARN(DUAL_OUTPUT_MODULE, "Cannot suspend output-start hotkeys: failed to save bindings for hotkey id %llu",
				 static_cast<unsigned long long>(id));
			scheduleOutputStartHotkeyRestore();
			return true;
		}
		m_outputStartHotkeyBindings.push_back({id, bindings});
	}

	for (const HotkeyBindingSnapshot &snapshot : m_outputStartHotkeyBindings)
		obs_hotkey_load_bindings(snapshot.id, nullptr, 0);
	scheduleOutputStartHotkeyRestore();
	return true;
}

void PLSDualOutputSceneCollectionGuard::restoreOutputStartHotkeys()
{
	if (!m_outputStartHotkeysSuspended)
		return;
	m_outputStartHotkeyRestoreCheckScheduled = false;

	if (qApp)
		qApp->removeEventFilter(this);
	for (const HotkeyBindingSnapshot &snapshot : m_outputStartHotkeyBindings) {
		obs_hotkey_load(snapshot.id, snapshot.bindings);
		obs_data_array_release(snapshot.bindings);
	}
	m_outputStartHotkeyBindings.clear();
	m_outputStartHotkeysSuspended = false;
#ifdef _WIN32
	g_outputStartApiCallsBlocked.store(false, std::memory_order_release);
	g_outputStartApiBlockLogged.store(false, std::memory_order_relaxed);
	releaseFrontendOutputTargets();
#endif
}

void PLSDualOutputSceneCollectionGuard::scheduleOutputStartHotkeyRestore()
{
	if (!m_outputStartHotkeysSuspended || m_outputStartHotkeyRestoreCheckScheduled)
		return;

	m_outputStartHotkeyRestoreCheckScheduled = true;
	QTimer::singleShot(0, this, [this]() {
		m_outputStartHotkeyRestoreCheckScheduled = false;
		if (!m_outputStartHotkeysSuspended)
			return;

		QWidget *modal = QApplication::activeModalWidget();
		if (!modal || !modal->isVisible()) {
			restoreOutputStartHotkeys();
		}
	});
}

bool PLSDualOutputSceneCollectionGuard::checkAndBlock(QAction *action, BlockRequestSource source)
{
	if (!action || !m_shouldBlock || !m_shouldBlock())
		return false;

	if (!action->property(SCENE_COLLECTION_NAME_PROPERTY).isValid() && !isStaticSceneCollectionAction(action))
		return false;

	if (source == BlockRequestSource::UserAction && m_suppressNextUserAction) {
		m_suppressNextUserAction = false;
		return true;
	}

	if (m_blockedHandler)
		m_blockedHandler();
	suppressNextUserAction();
	return true;
}

bool PLSDualOutputSceneCollectionGuard::blockSceneCollectionRequest()
{
	if (!m_shouldBlock || !m_shouldBlock())
		return false;

	if (m_blockedHandler)
		m_blockedHandler();
	return true;
}

void PLSDualOutputSceneCollectionGuard::cleanupApiProxyBindings()
{
	for (qsizetype index = m_apiProxyBindings.size(); index > 0; --index) {
		const ApiProxyBinding &binding = m_apiProxyBindings.at(index - 1);
		if (binding.guardedAction && binding.proxy)
			continue;

		if (binding.guardedAction)
			binding.guardedAction->setProperty(API_PROXY_INSTALLED_PROPERTY, false);
		delete binding.proxy.data();
		m_apiProxyBindings.removeAt(index - 1);
	}
}

void PLSDualOutputSceneCollectionGuard::removeApiProxyFor(QAction *action)
{
	if (!action)
		return;

	for (qsizetype index = m_apiProxyBindings.size(); index > 0; --index) {
		ApiProxyBinding &binding = m_apiProxyBindings[index - 1];
		if (binding.guardedAction != action)
			continue;

		binding.guardedAction->setProperty(API_PROXY_INSTALLED_PROPERTY, false);
		QPointer<QAction> proxy = binding.proxy;
		m_apiProxyBindings.removeAt(index - 1);
		// -- ai generated begin
		if (proxy) {
			if (m_menu)
				m_menu->removeAction(proxy.data());
			proxy->deleteLater();
		}
		// -- ai generated end
		return;
	}
}

QAction *PLSDualOutputSceneCollectionGuard::findActionByFileName(const QString &fileName) const
{
	if (!m_menu)
		return nullptr;

	for (QAction *action : m_menu->actions()) {
		if (!action || action->property(API_PROXY_PROPERTY).toBool())
			continue;

		const QVariant fileNameProperty = action->property(SCENE_COLLECTION_FILE_NAME_PROPERTY);
		if (fileNameProperty.isValid() && fileNameProperty.toString() == fileName)
			return action;
	}

	return nullptr;
}

void PLSDualOutputSceneCollectionGuard::triggerApiProxy(QPointer<QAction> proxy, QPointer<QAction> guardedAction)
{
	if (!proxy)
		return;

	if (checkAndBlock(proxy.data(), BlockRequestSource::FrontendApi)) {
		return;
	}

	if (guardedAction) {
		guardedAction->trigger();
		return;
	}

	if (QAction *current = findActionByFileName(proxy->property(SCENE_COLLECTION_FILE_NAME_PROPERTY).toString())) {
		current->trigger();
		return;
	}

	PLS_WARN(DUAL_OUTPUT_MODULE, "Scene Collection API proxy ignored because its frontend action no longer exists");
}

void PLSDualOutputSceneCollectionGuard::suppressNextUserAction()
{
	m_suppressNextUserAction = true;
	QTimer::singleShot(0, this, [this]() { m_suppressNextUserAction = false; });
}

void PLSDualOutputSceneCollectionGuard::installApiProxies()
{
	if (!m_menu)
		return;

	const QList<QAction *> actions = m_menu->actions();
	for (QAction *action : actions)
		installApiProxy(action);
}

void PLSDualOutputSceneCollectionGuard::installApiProxy(QAction *action)
{
	cleanupApiProxyBindings();

	if (!m_menu || !action || action->property(API_PROXY_PROPERTY).toBool() || action->property(API_PROXY_INSTALLED_PROPERTY).toBool() ||
	    !action->property(SCENE_COLLECTION_NAME_PROPERTY).isValid() || !action->property(SCENE_COLLECTION_FILE_NAME_PROPERTY).isValid())
		return;

	action->setProperty(API_PROXY_INSTALLED_PROPERTY, true);

	auto *proxy = new QAction(action->text(), m_menu);
	proxy->setProperty(API_PROXY_PROPERTY, true);
	proxy->setProperty(SCENE_COLLECTION_NAME_PROPERTY, action->property(SCENE_COLLECTION_NAME_PROPERTY));
	proxy->setProperty(SCENE_COLLECTION_FILE_NAME_PROPERTY, action->property(SCENE_COLLECTION_FILE_NAME_PROPERTY));
	proxy->setVisible(false);
	// QAction::activate permits explicit trigger() calls on an invisible action as
	// long as it was not explicitly disabled. Keep that intent explicit here.
	proxy->setEnabled(true);

	QPointer<QAction> guardedAction(action);
	QObject::connect(proxy, &QAction::triggered, this, [this, proxy, guardedAction]() { triggerApiProxy(proxy, guardedAction); });

	m_apiProxyBindings.push_back({guardedAction, proxy});
	m_menu->insertAction(action, proxy);
}
