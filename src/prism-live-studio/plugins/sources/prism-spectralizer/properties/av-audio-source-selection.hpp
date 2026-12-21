/*************************************************************************
 * This file is part of spectralizer
 * https://github.com/univrsal/spectralizer
 * Copyright 2020 univrsal <universailp@web.de>.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 2 of the License.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *************************************************************************/

#pragma once

// Audio-source picker selection rule, kept free of Qt and libobs
// so it stays unit-testable.

#include <functional>
#include <string>
#include <vector>

// Which item the audio-source combo must end up showing after it is rebuilt from a fresh enumeration.
struct AudioSourceSelection {
	// The stored name is a valid choice that the current enumeration does not offer, so it has to be
	// appended to the rebuilt list for the selection to be representable.
	bool appendStoredName = false;
	// Empty means "No Source".
	std::string selected;
};

// stillExists answers "does a source with this name still exist", NOT "is it producing audio right
// now": a paused media file or a momentarily silent source drops out of pickerNames yet stays a
// restorable choice, while a device disabled in Settings is destroyed and must not survive.
// Only consulted when the stored name is non-empty and absent from pickerNames, and required to be
// callable: an empty predicate throws std::bad_function_call rather than answering "gone", because
// that answer would silently discard the user's stored source.
AudioSourceSelection resolveAudioSourceSelection(const std::string &storedName, const std::vector<std::string> &pickerNames, const std::function<bool(const std::string &)> &stillExists);
