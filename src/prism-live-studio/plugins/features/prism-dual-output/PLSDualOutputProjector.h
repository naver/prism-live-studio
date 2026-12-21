/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <obs.h>

#include <OBSQTDisplay.hpp>

#include <qpointer.h>
#include <qrect.h>

class QScreen;

// Standalone projector window for the vertical canvas. The frontend projector API
// cannot serve here: it resolves sources BY NAME (shadow scenes share their
// horizontal partner's name) and a Scene projector pins one scene instead of
// following the canvas output through scene switches and the vertical transition.
// Interaction replicates OBSProjector: Escape / right-click close, fullscreen per
// monitor, windowed mode with resize-to-content, always-on-top seeded from the user
// config, cursor hiding on fullscreen per HideProjectorCursor.
class PLSDualOutputProjector : public OBSQTDisplay {
	Q_OBJECT

public:
	explicit PLSDualOutputProjector(obs_canvas_t *canvas, int monitor);
	~PLSDualOutputProjector() override;

	// Monitor menu entry text, formatted exactly like the frontend projector menus
	// (name: physical size @ origin); shared with the preview's context menu.
	static QString formatMonitor(int index, const QScreen *screen);

	// Synchronously removes the draw callback (blocks until an in-flight callback
	// returns). MUST run before the canvas mix is torn down: close() only queues the
	// deletion (WA_DeleteOnClose -> deleteLater) and on Windows a hidden window keeps
	// its display, so the render thread would keep drawing from the freed mix until
	// the deferred destructor finally runs.
	void detach();
	// Re-adds the draw callback after a detach() once the canvas mix is valid again
	// (video reset / collection switch survival). No-op without a display.
	void attach();
	// Swaps the rendered canvas (detaches first - the draw callback reads m_canvas
	// unsynchronized, so it may only change while no callback can run). nullptr
	// parks the projector: the window stays up and draws nothing until the next
	// setCanvas + attach.
	void setCanvas(obs_canvas_t *canvas);
	// Screen IDENTITY of a fullscreen projector (null while windowed). Not the index:
	// removing a lower-numbered screen shifts every later index, so a stored index stops
	// naming the screen this window actually sits on - and the "one fullscreen projector
	// per screen" rule would then fail to recognise its own window.
	QScreen *targetScreen() const; // defined in the .cpp: QPointer needs the complete type

protected:
	void mousePressEvent(QMouseEvent *event) override;

private:
	static void drawProjector(void *data, uint32_t cx, uint32_t cy);
	void setMonitor(int monitor);
	void updateHideCursor();
	void updateTitle();
	void openFullScreen(int monitor);
	void openWindowed();
	void resizeToContent();
	void applyAlwaysOnTop(bool enable);

	obs_canvas_t *m_canvas = nullptr; // owned ref, released in the destructor
	int m_monitor = -1;               // -1 = windowed; index only, see targetScreen()
	QPointer<QScreen> m_screen;       // fullscreen target by identity (auto-nulls on unplug)
	bool m_alwaysOnTop = false;
	QRect m_previousGeometry; // windowed geometry preserved across fullscreen trips
	bool m_callbackAdded = false;
};
