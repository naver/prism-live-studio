/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef DASHBOARDSTATESTORE_H
#define DASHBOARDSTATESTORE_H

#include <QObject>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QTimer>

#include <IChannelDashboard.h>
#include <PlatformStateFile.h>

class DashboardStateStore final : public QObject {
	Q_OBJECT

public:
	struct OrderedUiData {
		pls::IChannelDashboard::UiData data;
		QList<bool> isNew;
	};

	explicit DashboardStateStore(QObject *parent = nullptr);
	~DashboardStateStore() override;

	void load();
	pls::PlatformState platformState(pls::PlatformId platformId) const;
	QJsonObject platformStateJson(pls::PlatformId platformId) const;
	void setPlatformState(pls::PlatformId platformId, const pls::PlatformState &state);
	bool saveUserLogin(pls::PlatformId platformId, const pls::PlatformState &state);
	QJsonObject platformExtensionState(pls::PlatformId platformId) const;
	void setPlatformExtensionState(pls::PlatformId platformId, const QJsonObject &state);
	QList<QPair<pls::PlatformId, QString>> channelKeys() const;
	OrderedUiData orderedUiData(bool isDefaultActive = false) const;
	pls::IChannelDashboard::UiData &uiData();
	const pls::IChannelDashboard::UiData &uiData() const;

	void saveUiData(const pls::IChannelDashboard::UiData &data, pls::SaveMode mode);
	void flushPlatformStateBestEffort();
	void flushDashboardUiBestEffort();
	void flushAllBestEffort();
	void resetOnAppLogout();

private:
	void loadPlatformState();
	void loadDashboardUiState();
	bool writeJsonWithQSaveFile(const QString &path, const QJsonObject &root) const;

	QString m_platformStatePath;
	QString m_dashboardUiStatePath;
	QJsonObject m_platformRoot;
	QJsonObject m_savedPlatformRoot;
	pls::PlatformStateFormat m_platformFileFormat = pls::PlatformStateFormat::Current;
	pls::IChannelDashboard::UiData m_uiData;
	QJsonObject m_savedUiRoot;
	QTimer m_uiSaveTimer;
	bool m_saveSuppressed = false;
};

#endif // DASHBOARDSTATESTORE_H
