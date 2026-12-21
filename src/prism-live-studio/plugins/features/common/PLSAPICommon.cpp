/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSAPICommon.h"
#include <qfileinfo.h>
#include <quuid.h>
#include <QCryptographicHash>
#include <QNetworkCookieJar>
#include <vector>
#include <liblog.h>
#include <libutils-api.h>
#include <pls-net-url.hpp>
#include <ctime>
#include <string>
#include <iomanip>
#include <sstream>
#include <time.h>
#include <PLSHelpIcon.h>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QTextLayout>
#include <QDialog>

const QString PLSErrCustomKey_LoadLiveInfoFailed = QStringLiteral("LoadLiveInfoFailed");
const QString PLSErrCustomKey_UploadImageFailed = QStringLiteral("UploadImageFailed");
const QString PLSErrCustomKey_StartLiveFailed_Single = QStringLiteral("StartLiveFailed_Single");
const QString PLSErrCustomKey_StartLiveFailed_Multi = QStringLiteral("StartLiveFailed_Multi");
const QString PLSErrCustomKey_StartRehearsalFailed = QStringLiteral("StartRehearsalFailed");
const QString PLSErrCustomKey_UpdateLiveInfoFailed = QStringLiteral("UpdateLiveInfoFailed");
const QString PLSErrCustomKey_BroadcastInfoPreparing = QStringLiteral("BroadcastInfoPreparing");
const QString PLSErrCustomKey_ChannelLoginFailedAgain = QStringLiteral("ChannelLoginFailedAgain");

using namespace std;

static std::string http_gmtime()
{
	//e.g. : Sat, 22 Aug 2015 11 : 48 : 50 GMT
	time_t now = time(nullptr);
	struct tm timeinfo;

#if defined(Q_OS_WIN)
	localtime_s(&timeinfo, &now);
#elif defined(Q_OS_MACOS)
	localtime_r(&now, &timeinfo);
#endif

	const char *fmt = "%a, %d %b %Y %H:%M:%S GMT";
	std::ostringstream os;
	os << std::put_time(&timeinfo, fmt);
	return os.str();
}

void PLSAPICommon::downloadImageAsync(QObject *receiver, const QString &imageUrl, const imageCallback &callback, bool ignoreCache, const QString &saveFilePath)
{
	if (imageUrl.isEmpty()) {
		PLS_INFO(MODULE_PlatformService, "%s url is empty", __FUNCTION__);
		callback(false, QString());
		return;
	}

	auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	if (ignoreCache) {
		_request.ignoreCache();
		_request.rawHeader("Cache-Control", QString("no-store, max-age=0"));
		_request.rawHeader("If-Modified-Since", http_gmtime());
	}
	_request.method(pls::http::Method::Get).url(imageUrl).receiver(receiver).forDownload().timeout(PRISM_NET_DOWNLOAD_TIMEOUT).result([callback, receiver](const pls::http::Reply &reply) {
		if (callback) {
			pls_async_call(receiver, [callback, ok = reply.isDownloadOk(), path = reply.downloadFilePath()]() { callback(ok, path); });
		}
	});
	if (saveFilePath.isEmpty()) {
		_request.saveDir(pls_get_temp_dir(QStringLiteral("prism-youtube-platform")));
	} else {
		_request.saveFilePath(saveFilePath);
	}
	pls::http::request(_request);
}

void PLSAPICommon::maskingUrlKeys(const pls::http::Request &_request, const QStringList &keys, pls::http::KrResponseBodyLog krResponseBodyLog)
{
	_request.withLog([keys](const QString &url) { return PLSAPICommon::maskingUrlKeys(url, keys); }, krResponseBodyLog);
}

void PLSAPICommon::maskingAfterUrlKeys(const pls::http::Request &_request, const QStringList &keys, pls::http::KrResponseBodyLog krResponseBodyLog)
{
	_request.withAfterLog([keys](const QString &url) { return PLSAPICommon::maskingUrlKeys(url, keys); }, pls::http::LogInclude::Fail, krResponseBodyLog);
}

QString PLSAPICommon::maskingUrlKeys(const QString &originUrl, const QStringList &keys)
{
	QString _urlString = originUrl;
	for (const auto &key : keys) {
		if (!key.isEmpty())
			_urlString.replace(key, pls_masking_person_info(key));
	}
	return _urlString;
}

bool PLSAPICommon::isTokenValid(long timestamp)
{
	const static int expiresDiff = 3 * 60; //3min
	auto differ = PLSDateTime::getNowTimeStamp();
	return ((timestamp - differ - expiresDiff) > 0);
}

QString PLSAPICommon::getMd5ImagePath(const QString &url)
{
	QString urlHash = QLatin1String(QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Md5).toHex());
	auto path = pls_get_temp_dir(QStringLiteral("prism-youtube-platform")) + "/" + urlHash;
	return path;
}

QString PLSAPICommon::getPairedString(const PLSAPICommon::privacyVec &pairs, const QString cmpStr, bool isCmpFirst, bool isCaseInsensitive)
{
	auto cmpFunc = [cmpStr, isCmpFirst, isCaseInsensitive](const auto &item) {
		const auto &thisItem = isCmpFirst ? item.first : item.second;
		return thisItem.compare(cmpStr, isCaseInsensitive ? Qt::CaseInsensitive : Qt::CaseSensitive) == 0;
	};
	auto itr = std::find_if(pairs.begin(), pairs.end(), cmpFunc);
	if (itr != pairs.end()) {
		return isCmpFirst ? itr->second : itr->first;
	}
	return QString();
}
