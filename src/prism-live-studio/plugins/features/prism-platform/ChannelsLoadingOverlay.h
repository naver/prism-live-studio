/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELSLOADINGOVERLAY_H
#define CHANNELSLOADINGOVERLAY_H

#include <memory>

#include <QFrame>
#include <QPixmap>

class PLSLoadingAnimation;

class ChannelsLoadingOverlay : public QFrame {
	Q_OBJECT

public:
	explicit ChannelsLoadingOverlay(QWidget *parent);
	~ChannelsLoadingOverlay() override;

protected:
	void paintEvent(QPaintEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	std::unique_ptr<PLSLoadingAnimation> m_loadingAnimation;
	QPixmap m_currentPixmap;
};

#endif // CHANNELSLOADINGOVERLAY_H
