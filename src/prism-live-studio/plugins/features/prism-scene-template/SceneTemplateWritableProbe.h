/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <util/platform.h>

#include <QByteArray>
#include <QString>
#include <QUuid>

// Cheap writability probe using OBS's own os_quick_write_utf8_file (the same primitive
// obs_data_save_json_safe wraps). Writes the real collection JSON bytes to a throwaway path
// unrelated to the real scene collection file, then deletes it immediately. Meant to run
// before obs_frontend_add_scene_collection so a failing install never creates/activates an
// empty collection in the first place. Using the real content (not a placeholder) also
// catches "just enough free space for a few bytes but not the full JSON" cases.
//
// The path includes a fresh UUID so it can never collide with an existing file, a concurrent
// call probing the same collection name, or a path an attacker could pre-place ahead of time
// (e.g. a symlink) -- unlike a purely name-derived path, which a second install of the same
// template or a pre-existing same-named file could collide with.
//
// safeCollectionName must already be filesystem-safe (see obsFileSafeName in
// SceneTemplateInstaller.cpp); this header has no dependency on that logic so it can be
// unit-tested in isolation.
inline bool isScenesDirWritable(const QString &scenesDir, const QString &safeCollectionName, const QByteArray &collectionJson)
{
	const QString probePath =
		scenesDir + QStringLiteral("/.scene_template_install_probe_") + safeCollectionName + QLatin1Char('_') + QUuid::createUuid().toString(QUuid::Id128) + QStringLiteral(".tmp");
	const QByteArray probePathUtf8 = probePath.toUtf8();
	bool ok = os_quick_write_utf8_file(probePathUtf8.constData(), collectionJson.constData(), static_cast<size_t>(collectionJson.size()), false);
	// Clean up unconditionally: os_quick_write_utf8_file's fopen() can succeed (creating an
	// empty/partial file on disk) and only fail on a later fwrite (e.g. disk nearly full --
	// exactly the scenario this probe exists to catch), so gating cleanup on `ok` would leave
	// that partial file behind. os_unlink() on a path that was never created is a harmless no-op.
	os_unlink(probePathUtf8.constData());
	return ok;
}
