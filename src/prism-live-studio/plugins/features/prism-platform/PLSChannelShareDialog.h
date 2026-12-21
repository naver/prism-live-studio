/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSCHANNELSHAREDIALOG_H
#define PLSCHANNELSHAREDIALOG_H

#include <memory>

#include <QDialog>
#include <QString>
#include <QUrl>

namespace Ui {
class PLSChannelShareDialog;
}

class QEvent;
class QTimer;

class PLSChannelShareDialog final : public QDialog {
	Q_OBJECT

public:
	explicit PLSChannelShareDialog(const QString &channelName, const QString &sharedUrl, QWidget *parent = nullptr);
	~PLSChannelShareDialog() override;

protected:
	bool event(QEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	static bool isSupportedUrl(const QUrl &url);
	static QUrl createFacebookUrl(const QString &sharedUrl);
	static QUrl createXUrl(const QString &channelName, const QString &sharedUrl);

	void openExternalUrl(const QUrl &url, const char *action);
	void updateUrlText();
	void copySharedUrlToClipboard();

	std::unique_ptr<Ui::PLSChannelShareDialog> ui;
	QString m_sharedUrlText;
	QUrl m_sharedUrl;
	QUrl m_facebookUrl;
	QUrl m_xUrl;
	QTimer *m_copiedResetTimer = nullptr;
};

#endif // PLSCHANNELSHAREDIALOG_H
