/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QDialog>
#include <QPixmap>
#include <QPointer>
#include <QVector>

#include <obs.hpp>

class QLabel;
class QFrame;
class QTimer;
class QThread;
class QMoveEvent;
class PLSObsPreviewController;
class PLSSourceSnapshot;
class PLSTextLoadingView;

namespace Ui {
class PLSTakeCameraSnapshot;
}

class PLSTakeCameraSnapshotTakeTimerMask : public QWidget {
	Q_OBJECT

public:
	explicit PLSTakeCameraSnapshotTakeTimerMask(QWidget *parent = nullptr);
	void start(int seconds = 3);
	void stop();

signals:
	void timeout();

private:
	QLabel *m_maskLabel = nullptr;
	QTimer *m_timer = nullptr;
	int m_seconds = 3;
};

class PLSTakeCameraSnapshot : public QDialog {
	Q_OBJECT

public:
	enum CloseMode { Hide, Destroy };

	explicit PLSTakeCameraSnapshot(const QString &camera, QWidget *parent = nullptr);
	~PLSTakeCameraSnapshot() override;

	QPixmap getSnapshot(CloseMode closeMode = Hide);

signals:
	void cancelled();

protected:
	void done(int result) override;
	bool eventFilter(QObject *watched, QEvent *event) override;
	void moveEvent(QMoveEvent *event) override;

private slots:
	void on_cameraList_currentIndexChanged(int index);
	void on_cameraSettingButton_clicked();
	void on_okButton_clicked();
	void on_cancelButton_clicked();
	void takeSnapshot();
	void checkSourceReady();

private:
	struct DeviceInfo {
		QString name;
		QString id;
	};

	static QVector<DeviceInfo> enumerateDevices();
	static const char *sourceId();
	static const char *devicePropertyName();
	static OBSSource findReusableSource(const QString &deviceId);

	void startDeviceEnumeration();
	void applyDevices(int generation, const QVector<DeviceInfo> &devices);
	void activateCamera(const QString &deviceId);
	void releaseSource();
	void cancelSnapshotTask();
	void resetWindowState();
	void showLoading(const QString &text);
	void hideLoading();
	void showUnavailable(const QString &text);
	void updateOverlayGeometry();

	Ui::PLSTakeCameraSnapshot *ui = nullptr;
	PLSObsPreviewController *m_previewController = nullptr;
	QFrame *m_cameraUninitMask = nullptr;
	QLabel *m_cameraUninitMaskText = nullptr;
	PLSTakeCameraSnapshotTakeTimerMask *m_timerMask = nullptr;
	QWidget *m_loadingBackground = nullptr;
	PLSTextLoadingView *m_loadingView = nullptr;
	QTimer *m_sourceReadyTimer = nullptr;
	QPointer<QThread> m_enumerationThread;
	QPointer<PLSSourceSnapshot> m_snapshotTask;
	OBSSource m_source;
	bool m_sourceShowing = false;
	bool m_sourceValid = false;
	bool m_closing = false;
	int m_enumerationGeneration = 0;
	int m_sourceReadyChecks = 0;
	QString m_camera;
	QPixmap m_snapshotImage;
	CloseMode m_closeMode = Hide;
};
