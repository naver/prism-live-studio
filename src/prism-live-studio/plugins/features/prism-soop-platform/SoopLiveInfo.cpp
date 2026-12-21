/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SoopLiveInfo.h"

#include <FrontendStreamingState.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>

#include <QAction>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace {
QString setupText()
{
	return QString::fromUtf8(obs_module_text("Soop.StreamSetup"));
}

QAction *streamSettingsAction()
{
	auto *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	return mainWindow ? mainWindow->findChild<QAction *>(QStringLiteral("action_Settings")) : nullptr;
}
SoopDestination readProfileDestination()
{
	// OBS lends this reference. The profile and its service are accessed on the frontend thread.
	auto *service = obs_frontend_get_streaming_service();
	if (!service || qstrcmp(obs_service_get_type(service), "rtmp_common") != 0)
		return {};

	const OBSDataAutoRelease settings = obs_service_get_settings(service);
	const QString name = QString::fromUtf8(obs_data_get_string(settings, "service"));
	static const QStringList names{QStringLiteral("SOOP"),      QStringLiteral("SOOP Korea"), QStringLiteral("SOOP Global"),
				       QStringLiteral("AfreecaTV"), QStringLiteral("Afreeca.TV"), QStringLiteral("아프리카TV")};
	if (!names.contains(name, Qt::CaseInsensitive))
		return {};

	const QString server = QString::fromUtf8(obs_service_get_connect_info(service, OBS_SERVICE_CONNECT_INFO_SERVER_URL));
	const QUrl url(server, QUrl::StrictMode);
	if (!url.isValid() || url.host().isEmpty() || (url.scheme() != QStringLiteral("rtmp") && url.scheme() != QStringLiteral("rtmps")))
		return {};
	const QString key = QString::fromUtf8(obs_service_get_connect_info(service, OBS_SERVICE_CONNECT_INFO_STREAM_ID));
	return key.trimmed().isEmpty() ? SoopDestination{} : SoopDestination{server, key};
}
}

SoopDestination currentSoopDestination()
{
	SoopDestination destination;
	pls_sync_call_mt([&destination] { destination = readProfileDestination(); });
	return destination;
}

SoopLiveInfo::SoopLiveInfo(const pls::ILivePlatformPtr &platform, QWidget *parent)
	: PLSLiveInfo(parent),
	  m_platform(platform),
	  m_status(new QLabel(this)),
	  m_settings(new QPushButton(QString::fromUtf8(obs_frontend_get_locale_string("Basic.Settings.Stream.StreamSettingsWarning")), this))
{
	auto *layout = new QVBoxLayout(this);
	m_status->setTextFormat(Qt::PlainText);
	m_status->setWordWrap(true);
	layout->addWidget(m_status);
	layout->addWidget(m_settings, 0, Qt::AlignLeft);
	connect(m_settings, &QPushButton::clicked, this, [this] {
		const QPointer<SoopLiveInfo> view(this);
		if (auto *action = streamSettingsAction(); action && !pls::frontendStreamingBusy())
			action->trigger();
		if (view)
			view->refreshLiveInfo();
	});
	refreshLiveInfo();
}

void SoopLiveInfo::refreshLiveInfo()
{
	const auto destination = currentSoopDestination();
	m_status->setText(destination.server.isEmpty() ? setupText() : QString::fromUtf8(obs_module_text("Soop.StreamReady")).arg(QUrl(destination.server).host()));
	m_settings->setEnabled(streamSettingsAction() && !pls::frontendStreamingBusy());
	emit liveInfoOperationFinished(true, {});
}

bool SoopLiveInfo::validateLiveInfo()
{
	return !currentSoopDestination().server.isEmpty();
}

void SoopLiveInfo::saveLiveInfo(bool)
{
	const bool ready = validateLiveInfo();
	emit liveInfoOperationFinished(ready, ready ? QString{} : setupText());
}

bool showSoopSettings(QWidget *parent, const pls::ILivePlatformPtr &platform)
{
	QPointer<QDialog> dialog = new QDialog(parent);
	dialog->setWindowTitle(platform->displayName());
	auto *layout = new QVBoxLayout(dialog);
	auto *info = new SoopLiveInfo(platform, dialog);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
	layout->addWidget(info);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, dialog.data(), &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, dialog.data(), &QDialog::reject);
	QObject::connect(info, &PLSLiveInfo::liveInfoOperationFinished, dialog.data(), [info, buttons] { buttons->button(QDialogButtonBox::Ok)->setEnabled(info->validateLiveInfo()); });
	info->refreshLiveInfo();
	dialog->resize(420, dialog->sizeHint().height());
	const bool ready = dialog->exec() == QDialog::Accepted && dialog && info->validateLiveInfo();
	delete dialog.data();
	return ready;
}
