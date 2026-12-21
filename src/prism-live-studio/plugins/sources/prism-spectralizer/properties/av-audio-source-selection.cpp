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

// Audio-source picker selection rule.

#include "av-audio-source-selection.hpp"

#include <algorithm>

AudioSourceSelection resolveAudioSourceSelection(const std::string &storedName, const std::vector<std::string> &pickerNames, const std::function<bool(const std::string &)> &stillExists)
{
	if (storedName.empty())
		return {};

	if (std::find(pickerNames.begin(), pickerNames.end(), storedName) != pickerNames.end())
		return {false, storedName};

	if (stillExists(storedName))
		return {true, storedName};

	return {};
}
