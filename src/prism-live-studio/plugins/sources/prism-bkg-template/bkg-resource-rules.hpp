/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

// Resource-validity rules shared by the background-template source, its catalog and
// its picker. Kept free of OBS/Qt (file existence is injected) so the rules can be reasoned about
// and exercised without a source instance or a filesystem.
//
// The rule they all encode: a background item is usable while its MEDIA file is on disk.
// The thumbnail is picker chrome that lives in our own appdata dir, and for MY motion
// imports it doubles as the pre-first-frame static frame -- but it is regenerable, so its
// absence must never invalidate the media (renaming a MY item's thumb.png
// used to drop the item from MY and blank the canvas).

namespace bkg {

enum class resource_type_t { RT_Image, RT_Video, RT_Unknown };

struct resource_paths_t {
	const char *file_path = nullptr;       // the imported/downloaded media itself
	const char *image_file_path = nullptr; // static frame: motion-off, or shown before the first video frame
};

inline bool is_usable_path(const char *path)
{
	return path && path[0];
}

// ExistsFn is any callable taking const char * and returning bool.
template<typename ExistsFn> bool path_on_disk(const char *path, ExistsFn exists)
{
	return is_usable_path(path) && exists(path);
}

template<typename ExistsFn> bool resource_valid(resource_type_t type, const resource_paths_t &paths, ExistsFn exists)
{
	if (type == resource_type_t::RT_Unknown) {
		return false;
	}
	return path_on_disk(paths.file_path, exists);
}

// Path for the image child source, or nullptr when it must stay unfed. A resolved-but-missing
// static frame yields nullptr rather than a dead path: refresh_child_active_locked() activates
// the image child before the first video frame arrives, so it would otherwise be handed a file
// that no longer exists.
template<typename ExistsFn> const char *image_path_to_use(resource_type_t type, bool is_motion_image, bool motion_enabled, const resource_paths_t &paths, ExistsFn exists)
{
	if (!resource_valid(type, paths, exists)) {
		return nullptr;
	}

	const char *candidate = nullptr;
	switch (type) {
	case resource_type_t::RT_Image:
		candidate = (is_motion_image && (!motion_enabled)) ? paths.image_file_path : paths.file_path;
		break;
	case resource_type_t::RT_Video:
		candidate = paths.image_file_path;
		break;
	default:
		return nullptr;
	}

	return path_on_disk(candidate, exists) ? candidate : nullptr;
}

// Path for the video child source, or nullptr when it must stay unfed.
template<typename ExistsFn> const char *video_path_to_use(resource_type_t type, bool motion_enabled, const resource_paths_t &paths, ExistsFn exists)
{
	if (!resource_valid(type, paths, exists)) {
		return nullptr;
	}
	if (type != resource_type_t::RT_Video) {
		return nullptr;
	}
	return motion_enabled ? paths.file_path : nullptr;
}

// Whether a MY item's missing thumbnail can be regenerated from its media file. Writing is
// restricted to our own appdata virtual_bg dir, matching the boundary check that guards
// thumbnail deletion, so a hand-edited attr can never make us write elsewhere.
inline bool needs_thumbnail_repair(bool media_exists, bool thumbnail_exists, bool thumbnail_under_app_data)
{
	return media_exists && (!thumbnail_exists) && thumbnail_under_app_data;
}

}
