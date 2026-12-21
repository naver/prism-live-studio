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

#include "av-settings-normalizer.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStringList>

#include <obs-data.h>
#include <obs.hpp>

#include "../av-util.hpp"

namespace {

QJsonValue canonicalizeJson(const QJsonValue &value)
{
	if (value.isArray()) {
		QJsonArray result;
		for (const QJsonValue &item : value.toArray())
			result.append(canonicalizeJson(item));
		return result;
	}

	if (!value.isObject())
		return value;

	const QJsonObject object = value.toObject();
	QStringList keys = object.keys();
	keys.sort(Qt::CaseSensitive);

	QJsonObject result;
	for (const QString &key : keys)
		result.insert(key, canonicalizeJson(object.value(key)));
	return result;
}

// Only ever call this on a COPY of the settings (see
// normalizedAudioVisualizerSettings): obs_data_erase() detaches and releases the whole item, which
// destroys the default registered by si.get_defaults along with the value — unlike obs_data_clear(),
// which keeps defaults (libobs/obs-data.c clear_item()). Erasing the live settings therefore left
// S_COLOR without a fallback, so the next "Defaults" click read 0 instead of 0xFFFFFFFF:
// vec4_from_rgba() unpacks that as RGBA(0,0,0,0), i.e. alpha 0, so every bar was drawn fully
// transparent and the preview looked empty while the colour swatch showed black — which is what
//  reported. The same applied to S_SOLID_COLOR / S_GRADIENT_COLOR, whose defaults exist
// precisely so Linear does not fall back to colour index 0.
void normalizeTemplateColorSettings(obs_data_t *settings)
{
	switch ((visual_mode)obs_data_get_int(settings, S_TEMPLATE_LIST)) {
	case visual_mode::VM_BASIC_BARS:
	case visual_mode::VM_FILLET_BARS:
		obs_data_erase(settings, S_SOLID_COLOR);
		obs_data_erase(settings, S_GRADIENT_COLOR);
		break;
	case visual_mode::VM_LINEAR_BARS:
		obs_data_erase(settings, S_COLOR);
		obs_data_erase(settings, S_GRADIENT_COLOR);
		break;
	case visual_mode::VM_GRADIENT_BARS:
		obs_data_erase(settings, S_COLOR);
		obs_data_erase(settings, S_SOLID_COLOR);
		break;
	default:
		break;
	}
}

} // namespace

QByteArray normalizedAudioVisualizerSettings(obs_data_t *settings)
{
	if (!settings)
		return {};

	const char *json = obs_data_get_json_with_defaults(settings);
	OBSDataAutoRelease copy = obs_data_create_from_json(json ? json : "{}");
	obs_data_set_int(copy, S_TAB, 0);
	normalizeTemplateColorSettings(copy);

	const char *out = obs_data_get_json(copy);
	QJsonParseError error;
	const QJsonDocument document = QJsonDocument::fromJson(out ? QByteArray(out) : QByteArray(), &error);
	if (error.error != QJsonParseError::NoError || !document.isObject())
		return {};

	return QJsonDocument(canonicalizeJson(document.object()).toObject()).toJson(QJsonDocument::Compact);
}
