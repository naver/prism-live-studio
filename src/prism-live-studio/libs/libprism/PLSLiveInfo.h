/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSLIVEINFO_H
#define PLSLIVEINFO_H

#include <QFrame>
#include <QIcon>
#include <QMetaObject>
#include <QString>

#include "libprism-globals.h"

class PLSTextLoadingView;
class QLabel;

struct LIBPRISM_API PLSLiveInfoSaveAlertResult {
	QString message;
};

class LIBPRISM_API PLSLiveInfo : public QFrame {
	Q_OBJECT

public:
	explicit PLSLiveInfo(QWidget *parent = nullptr);
	~PLSLiveInfo() override;

	// Returns the channel icon for the requested state. isError is false for normal and true for error.
	virtual QIcon channelIcon(bool isError) const = 0;

	// Refreshes the platform live information. The first refresh and a user-requested retry use the same entry point.
	virtual void refreshLiveInfo() = 0;

	// Validates required fields, field formats, platform state, and platform-specific broadcast requirements.
	virtual bool validateLiveInfo() = 0;

	virtual bool hasLiveInfoChanges() const = 0;

	// Saves the current platform live information with Go Live context.
	virtual void saveLiveInfo(bool isPrepareLive) = 0;

	// Handles a Go Live button click after live information has been saved and before streaming starts.
	// Return true when the concrete channel has handled the click (for example, by showing
	// an alert) and the caller must stop the Go Live flow.
	virtual bool handleGoLiveClicked() { return false; }

	// Invalidates pending refresh or save results so that they can no longer update this view.
	virtual void cancelPendingLiveInfoRequests() = 0;

	static QWidget *createOutputSettingGuideButton(QWidget *parent, const QString &text);

	static void setRequiredLabelText(QLabel *label, const QString &text);

protected:
	void setLoadingText(const QString &text);
	void showLoading();
	void hideLoading();
	void resizeEvent(QResizeEvent *event) override;

signals:
	void liveInfoTokenExpired();
	// Reports the current final status. The error message is empty when every LiveInfo condition succeeds.
	// Concrete LiveInfo implementations opt in to the reconnect UX by reporting tokenExpired as true.
	// canRetry controls the retry action without hiding the error icon or message.
	void liveInfoOperationFinished(bool success, const QString &errorMessage, bool tokenExpired = false, bool canRetry = true);
	void liveInfoSaveAlertHandled(const PLSLiveInfoSaveAlertResult &result);

private:
	PLSTextLoadingView *m_loadingView = nullptr;
	QMetaObject::Connection m_loadingScrollConnection;
};

#endif // PLSLIVEINFO_H
