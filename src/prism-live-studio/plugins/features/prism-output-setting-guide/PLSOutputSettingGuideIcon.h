/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSOUTPUTSETTINGGUIDEICON_H
#define PLSOUTPUTSETTINGGUIDEICON_H

#include <QLabel>
#include <QPixmap>
#include <QString>

class PLSOutputSettingGuideIcon : public QLabel {
	Q_OBJECT

public:
	explicit PLSOutputSettingGuideIcon(QWidget *parent = nullptr);

	void setPixmapPaths(const QString &avatarPath, const QString &badgePath = QString());

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	void rebuildPixmapCache();

	QString m_avatarPath;
	QString m_badgePath;
	QPixmap m_avatar;
	QPixmap m_badge;
	qreal m_cachedDevicePixelRatio = 0.0;
};

#endif // PLSOUTPUTSETTINGGUIDEICON_H
