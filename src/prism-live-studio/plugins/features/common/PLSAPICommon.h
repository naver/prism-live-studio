/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QObject>
#include <libhttp-client.h>
#include <vector>
#include <PLSDateTime.h>

extern const QString PLSErrCustomKey_LoadLiveInfoFailed;
extern const QString PLSErrCustomKey_UploadImageFailed;
extern const QString PLSErrCustomKey_StartLiveFailed_Single;
extern const QString PLSErrCustomKey_StartLiveFailed_Multi;
extern const QString PLSErrCustomKey_StartRehearsalFailed;
extern const QString PLSErrCustomKey_UpdateLiveInfoFailed;
extern const QString PLSErrCustomKey_BroadcastInfoPreparing;
extern const QString PLSErrCustomKey_ChannelLoginFailedAgain;

// Shared by PLSAPICommon.cpp and PLSAPIYoutube.cpp (single source of truth; old code duplicated
// this per-file, which doesn't compile across translation units). PRISM_NET_REQUEST_TIMEOUT and
// PRISM_NET_DOWNLOAD_TIMEOUT already exist in libprism (pls-net-url.hpp) with the same values;
// callers get those via that header instead of redeclaring them here.
inline constexpr auto MODULE_PlatformService = "PlatformService";

class PLSAPICommon : public QObject {
	Q_OBJECT
public:
	enum class RefreshType {
		NotRefresh = 0,
		CheckRefresh,
		ForceRefresh,
	};
	enum class PLSApiType { Normal = 0, StartLive = 1, Update = 2, UploadImage = 4 };

	using dataCallback = std::function<void(QByteArray data)>;
	using errorCallback = std::function<void(int code, QByteArray data, QNetworkReply::NetworkError error)>;
	using imageCallback = std::function<void(bool ok, const QString &imagePath)>;
	using uploadImageCallback = std::function<void(bool isOK, const QString &imageUrl)>;
	using privacyVec = std::vector<std::pair<QString /*english*/, QString /*localized*/>>;

	static void downloadImageAsync(QObject *receiver, const QString &imageUrl, const imageCallback &callback, bool ignoreCache = false, const QString &savePath = {});
	static void maskingUrlKeys(const pls::http::Request &_request, const QStringList &keys, pls::http::KrResponseBodyLog krResponseBodyLog = pls::http::KrResponseBodyLog::Omit);
	static void maskingAfterUrlKeys(const pls::http::Request &_request, const QStringList &keys, pls::http::KrResponseBodyLog krResponseBodyLog = pls::http::KrResponseBodyLog::Omit);
	static QString maskingUrlKeys(const QString &originUrl, const QStringList &keys);

	static bool isTokenValid(long timestamp);

	static QString getMd5ImagePath(const QString &url);

	static QString getPairedString(const PLSAPICommon::privacyVec &pairs, const QString cmpStr, bool isCmpFirst, bool isCaseInsensitive = true);

	template<typename T> static void sortScheduleListsByCustom(std::vector<T> &datas)
	{
		sort(datas.begin(), datas.end(), [](const T &lhs, const T &rhs) { return lhs.timeStamp > rhs.timeStamp; });
		std::vector<T> lists = datas;
		datas.clear();

		auto nowTime = PLSDateTime::getNowTimeStamp();
		for (const auto &info : lists) {
			auto scheduleTime = info.timeStamp;
			bool expired = nowTime > scheduleTime;
			if (expired) {
				datas.push_back(info);
			} else {
				datas.insert(datas.begin(), info);
			}
		}
	};

	template<typename T> inline static bool getErrorCallBack(const QByteArray &data, T &refObj, QString &errorMsg, const QString &key)
	{
		auto doc = QJsonDocument::fromJson(data);
		if (!doc.isObject()) {
			errorMsg = " doc is not object";
			return false;
		}
		auto obj = doc.object();
		if (!obj.contains(key)) {
			errorMsg = key + " does not exist";
			return false;
		}

		QJsonValue valJson = obj[key];
		bool isIgnoreEmpty = false;
		T val;
		if constexpr (std::is_same_v<QString, T>) {
			val = valJson.toString();
		} else if constexpr (std::is_same_v<QJsonObject, T>) {
			val = valJson.toObject();
		} else if constexpr (std::is_same_v<QJsonArray, T>) {
			val = valJson.toArray();
			isIgnoreEmpty = true;
		} else {
			qDebug() << "not support this type, please add it";
			assert(false);
		}
		if (val.isEmpty() && !isIgnoreEmpty) {
			errorMsg = key + " is empty";
			return false;
		}
		refObj = val;
		return true;
	};

private:
	enum class PLSNetMehod {
		PUT = 0,
		POST,
		GET,
	};
};
