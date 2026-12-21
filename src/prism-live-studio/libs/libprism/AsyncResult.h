/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef ASYNCRESULT_H
#define ASYNCRESULT_H

#include <atomic>
#include <memory>
#include <shared_mutex>

#include <qeventloop.h>
#include <qlist.h>

namespace pls {
template<typename T> class AsyncResultImpl : public std::enable_shared_from_this<AsyncResultImpl<T>> {
	using _base = std::enable_shared_from_this<AsyncResultImpl<T>>;

	mutable std::shared_mutex m_mutex;
	QList<std::shared_ptr<QEventLoop>> m_els;
	bool m_ready = false;
	T m_value;

	template<typename T> static std::weak_ptr<T> toWeakPtr(std::shared_ptr<T> ptr) { return ptr; }
	template<typename Fn> static void asyncCall(std::shared_ptr<QEventLoop> el, Fn fn) { QMetaObject::invokeMethod(el.get(), fn, Qt::QueuedConnection); }

public:
	AsyncResultImpl(const T &value) : m_value(value) {}
	bool ready() const
	{
		std::shared_lock lock(m_mutex);
		return m_ready;
	}
	T value()
	{
		{
			std::shared_lock lock(m_mutex);
			if (m_ready)
				return m_value;
		}

		{
			std::unique_lock lock(m_mutex);
			if (m_ready)
				return m_value;

			auto el = std::make_shared<QEventLoop>();
			m_els.append(el);

			asyncCall(el, [wt = _base::weak_from_this(), wel = toWeakPtr(el)]() {
				if (auto t = wt.lock(); t && t->ready())
					if (auto el = wel.lock(); el)
						asyncCall(el, "quit");
			});

			lock.unlock();
			el->exec();
		}

		std::shared_lock lock(m_mutex);
		return m_value;
	}
	void setValue(const T &value)
	{
		{
			std::shared_lock lock(m_mutex);
			if (m_ready)
				return;
		}

		std::unique_lock lock(m_mutex);
		if (m_ready)
			return;

		m_ready = true;
		m_value = value;

		for (auto el : m_els)
			asyncCall(el, "quit");
		m_els.clear();
	}
	void clear()
	{
		{
			std::shared_lock lock(m_mutex);
			if (!m_ready)
				return;
		}

		std::unique_lock lock(m_mutex);
		m_ready = false;
		m_value = T();
	}
};
template<typename T> class AsyncResult {
	std::shared_ptr<AsyncResultImpl<T>> m_impl;

public:
	AsyncResult(const T &value) : m_impl(std::make_shared<AsyncResultImpl<T>>(value)) {}
	AsyncResult(const AsyncResult &other) : m_impl(other.m_impl) {}
	AsyncResult(AsyncResult &&other) noexcept : m_impl(std::move(other.m_impl)) {}
	~AsyncResult() = default;

	bool ready() const { return m_impl->ready(); }
	T value() { return m_impl->value(); }
	void setValue(const T &value) { m_impl->setValue(value); }
	void clear() { m_impl->clear(); }
};
template<> class AsyncResult<void> {
	std::shared_ptr<AsyncResultImpl<bool>> m_impl;

public:
	AsyncResult() : m_impl(std::make_shared<AsyncResultImpl<bool>>(false)) {}
	AsyncResult(const AsyncResult &other) : m_impl(other.m_impl) {}
	AsyncResult(AsyncResult &&other) noexcept : m_impl(std::move(other.m_impl)) {}
	~AsyncResult() = default;

	bool ready() const { return m_impl->ready(); }
	void value() { m_impl->value(); }
	void setValue() { m_impl->setValue(true); }
	void clear() { m_impl->clear(); }
};
}

#endif // ASYNCRESULT_H
