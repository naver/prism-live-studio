/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSLiveInfo.h"

#include <QAbstractSlider>
#include <QCheckBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>

#include "IOutputSettingGuide.h"
#include "InstanceManager.h"
#include "PLSTextLoadingView.h"

namespace {
QWidget *createOutputSettingGuideButtonImpl(QWidget *parent, const QString &text)
{
	auto *frame = new QFrame(parent);
	frame->setObjectName(QStringLiteral("ResolutionFrame"));
	frame->setFrameShape(QFrame::NoFrame);
	auto *layout = new QHBoxLayout(frame);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(5);
	auto *button = new QCheckBox(text, frame);
	button->setObjectName(QStringLiteral("ToResolutionBtn"));
	layout->addWidget(button, 0, Qt::AlignRight);
	QObject::connect(button, &QCheckBox::clicked, parent, [parent, button]() {
		button->setChecked(false);
		if (auto guide = pls_query_instance<pls::IOutputSettingGuide>(pls::IID::OutputSettingGuide))
			guide->setVisibleOfGuide(parent);
	});
	return frame;
}

// Walks from a content widget up its parent chain to find the enclosing QScrollArea
// and returns the vertical scrollbar. Unlike a single-level parent check, this handles
// intermediate widgets (e.g. scrollAreaWidgetContents) between the widget and the scroll area.
QScrollBar *parentVerticalScrollBar(QWidget *w)
{
	for (QWidget *p = w ? w->parentWidget() : nullptr; p; p = p->parentWidget()) {
		if (auto *scrollArea = qobject_cast<QScrollArea *>(p))
			return scrollArea->verticalScrollBar();
	}
	return nullptr;
}
}

PLSLiveInfo::PLSLiveInfo(QWidget *parent) : QFrame(parent)
{
	m_loadingView = new PLSTextLoadingView(QString(), this);
	m_loadingView->setObjectName(QStringLiteral("loadingView"));
	m_loadingView->setAttribute(Qt::WA_StyledBackground, true);
	m_loadingView->setGeometry(rect());
	m_loadingView->hide();
}

void PLSLiveInfo::setRequiredLabelText(QLabel *label, const QString &text)
{
	if (!label)
		return;

	label->setTextFormat(Qt::RichText);
	label->setText(QStringLiteral("<html><head/><body><p style='white-space: pre-wrap;'>%1<span style='color:#c34151;font-weight:normal;'> *</span></p></body></html>")
				  .arg(text.toHtmlEscaped()));
}

PLSLiveInfo::~PLSLiveInfo() = default;

void PLSLiveInfo::setLoadingText(const QString &text)
{
	if (m_loadingView)
		m_loadingView->setLoadingText(text);
}

void PLSLiveInfo::showLoading()
{
	if (!m_loadingView)
		return;

	m_loadingView->setGeometry(isVisible() ? visibleRegion().boundingRect() : rect());
	m_loadingView->show();
	m_loadingView->raise();

	if (m_loadingScrollConnection)
		return;

	if (auto *scrollBar = parentVerticalScrollBar(this)) {
		m_loadingScrollConnection = connect(scrollBar, &QAbstractSlider::valueChanged, this, [this]() {
			if (m_loadingView && m_loadingView->isVisible())
				m_loadingView->setGeometry(visibleRegion().boundingRect());
		});
	}
}

void PLSLiveInfo::hideLoading()
{
	if (!m_loadingView)
		return;
	m_loadingView->hide();
	if (!m_loadingScrollConnection)
		return;
	disconnect(m_loadingScrollConnection);
	m_loadingScrollConnection = {};
}

QWidget *PLSLiveInfo::createOutputSettingGuideButton(QWidget *parent, const QString &text)
{
	return createOutputSettingGuideButtonImpl(parent, text);
}

void PLSLiveInfo::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	if (!m_loadingView)
		return;

	if (m_loadingView->isVisible())
		m_loadingView->setGeometry(visibleRegion().boundingRect());
	else
		m_loadingView->setGeometry(rect());
}
