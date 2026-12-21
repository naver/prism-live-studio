/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSTEXTLOADINGVIEW_H
#define PLSTEXTLOADINGVIEW_H

#include "libprism-globals.h"

#include <QString>
#include <QWidget>

#include <memory>

class QHideEvent;
class QLabel;
class PLSLoadingAnimation;
class QPixmap;
class QShowEvent;

class LIBPRISM_API PLSTextLoadingView : public QWidget {
public:
	explicit PLSTextLoadingView(const QString &text, QWidget *parent = nullptr, const QString &pathImage = QString());
	~PLSTextLoadingView() override;

	void setLoadingText(const QString &text);
	QString loadingText() const;
	void setDrawBackground(bool draw);

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void paintEvent(QPaintEvent *event) override;

private:
	void setLoadingPixmap(const QPixmap &pixmap);
	void cacheThemeState();
	void createThemeLoadingAnimation();

	QWidget *m_panel = nullptr;
	QLabel *m_loadingLabel = nullptr;
	QLabel *m_textLabel = nullptr;
	std::unique_ptr<PLSLoadingAnimation> m_loadingAnimation;
	bool m_isDarkTheme = true;
	bool m_drawBackground = true;

	static constexpr int SPINNER_SIZE = 24;
	static constexpr int SPACING = 5;
};

#endif // PLSTEXTLOADINGVIEW_H
