/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QFrame>

#include <functional>
#include <memory>

namespace Ui {
class PLSOnboardingStepWindow;
}

class PLSOnboardingStepWindow final : public QFrame {
public:
	inline static constexpr int kOuterShadowMargin = 20;

	PLSOnboardingStepWindow(QWidget *parent, std::function<void()> backCallback, std::function<void()> nextCallback);
	~PLSOnboardingStepWindow() override;

	void setStep(int step);

protected:
	void closeEvent(QCloseEvent *event) override;

private:
	std::unique_ptr<Ui::PLSOnboardingStepWindow> m_ui;
	std::function<void()> m_backCallback;
	std::function<void()> m_nextCallback;
};
