/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSRTMPDIALOG_HPP
#define PLSRTMPDIALOG_HPP

#include "CustomRtmpPlatform.h"

#include <QDialog>

#include <functional>

namespace Ui {
class PLSRtmpDialog;
}

class PLSRtmpChannelView;

class PLSRtmpDialog : public QDialog {
	Q_OBJECT

public:
	explicit PLSRtmpDialog(CustomRtmpDialogMode mode, const CustomRtmpChannelData &initialData = {}, const QString &presetName = {}, QWidget *parent = nullptr);
	~PLSRtmpDialog() override;

	CustomRtmpChannelData data() const;
	void setNameValidator(std::function<bool(const QString &name, QString *errorText)> validator);

private slots:
	void onSaveClicked();
	void onCancelClicked();

private:
	Ui::PLSRtmpDialog *ui = nullptr;
	PLSRtmpChannelView *m_view = nullptr;
};

#endif // PLSRTMPDIALOG_HPP
