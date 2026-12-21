/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "CommonCSS.h"

#include <qdir.h>
#if _DEBUG
#include <qfilesystemwatcher.h>
#endif
#include <qpointer.h>
#include <qwidget.h>

#include <libutils-api.h>

#include "EventBus.h"
#include "InstanceManager.h"
#include "IOBSThemeAPI.h"
#include "libprism.h"

namespace {
constexpr auto COMMON_CSS_PROPERTY_NAME = "$.QWidget.common.cssNames";
constexpr auto CSSLIST_PROPERTY_NAME = "$.QWidget.plugin.cssList";

class CommonCSSImpl : public pls::ICommonCSS {
#if _DEBUG
	QFileSystemWatcher m_watcher;
#endif
	QHash<QString, QPair<std::function<QString(const char *name)>, QSet<const QWidget *>>> m_names;
	QMap<const QWidget *, QPointer<QWidget>> m_widgets;

public:
	CommonCSSImpl()
	{
		QObject::connect(pls_event_bus(), &pls::EventBus::themeChanging, [this]() { onThemeChanging(); });
		QObject::connect(pls_event_bus(), &pls::EventBus::themeChanged, [this]() { onThemeChanged(); });
#if _DEBUG
		QObject::connect(&m_watcher, &QFileSystemWatcher::fileChanged, [this](const QString &path) { onFileChanged(path); });
#endif
	}

	static CommonCSSImpl *instance()
	{
		static CommonCSSImpl s_instance;
		return &s_instance;
	}

	static QVariantHash toVariantHash(const pls::CssList &cssList)
	{
		QVariantHash vhash;
		for (const auto &css : cssList)
			vhash[css.name] = css.cssNames;
		return vhash;
	}
	static pls::CssList toCssList(const QVariantHash &vhash)
	{
		pls::CssList cssList;
		for (auto i = vhash.begin(), end = vhash.end(); i != end; ++i)
			cssList.append(pls::Css{i.key(), i.value().toStringList()});
		return cssList;
	}

	bool hasName(const QString &name) const override { return m_names.find(name) != m_names.end(); }
	void addName(const QString &name, std::function<QString(const char *name)> &&file) override
	{
		auto &plugin = m_names[name];
		plugin.first = std::move(file);
		addDir(name, plugin.first("resources"));
	}
	QString loadCss(const pls::CssList &cssList, const QStringList &commonCss) const override
	{
		if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
			return loadCss(theme, cssList, commonCss);
		return QString();
	}

#if _DEBUG
	void watchDir(const QDir &dir)
	{
		for (const auto &fi : dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)) {
			if (fi.isDir()) {
				watchDir(fi.absoluteFilePath());
			} else if (auto suffix = fi.suffix(); !suffix.compare(QStringLiteral("css"), Qt::CaseInsensitive)) {
				m_watcher.addPath(fi.absoluteFilePath());
			}
		}
	}
#endif

	void addDir(const QString &prefix, const QString &path)
	{
		if (prefix.isEmpty() || path.isEmpty())
			return;

		QDir::addSearchPath(prefix, path);
#if _DEBUG
		watchDir(path + "/css");
#endif
	}

#if _DEBUG
	QWidget *checkWidget(const QWidget *widget) const
	{
		if (auto iter = m_widgets.find(widget); iter != m_widgets.end())
			return iter.value();
		return nullptr;
	}
#endif

	void add(const QString &name, QWidget *widget)
	{
		QObject::connect(widget, &QWidget::destroyed, [name, widget, this]() { remove(name, widget); });
		m_names[name].second.insert(widget);
		m_widgets[widget] = widget;
	}
	void remove(const QString &name, const QWidget *widget)
	{
		m_names[name].second.remove(widget);
		m_widgets.remove(widget);
	}
	void clear(QWidget *widget)
	{
		if (widget)
			widget->setStyleSheet(QString());
	}
	void update(QWidget *widget, pls::IOBSThemeAPIPtr theme)
	{
		if (!widget || !theme)
			return;

		auto commonCss = widget->property(COMMON_CSS_PROPERTY_NAME).toStringList();
		auto cssList = toCssList(widget->property(CSSLIST_PROPERTY_NAME).toHash());
		auto css = loadCss(theme, cssList, commonCss);
		widget->setStyleSheet(css);
	}
	void onThemeChanging()
	{
		for (auto widget : m_widgets)
			clear(widget);
	}
	void onThemeChanged()
	{
		auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
		for (auto widget : m_widgets)
			update(widget, theme);
	}
#if _DEBUG
	void onFileChanged(const QString &path)
	{
		auto parts = path.split(QRegularExpression(R"([/\\])"), Qt::SkipEmptyParts);
		auto pluginName = findFirstIf(parts, QStringLiteral("obs-plugins"));
		auto cssDirName = findFirstIf(parts, QStringLiteral("css"));
		auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
		if (!theme || pluginName.isEmpty() || cssDirName.isEmpty())
			return;

		if (!(pls_is_equal(theme->name(), cssDirName, Qt::CaseInsensitive)                                  //
		      || pls_is_equal(cssDirName, QStringLiteral("Common"), Qt::CaseInsensitive)                    //
		      || pls_is_equal(pls_theme_resource_dir(), cssDirName, Qt::CaseInsensitive)                      //
		      || theme->isPrism() && pls_is_equal(cssDirName, QStringLiteral("Prism"), Qt::CaseInsensitive)))
			return;

		if (auto iter = m_names.find(pluginName); iter != m_names.end())
			for (auto widget : iter.value().second)
				update(checkWidget(widget), theme);
	}
	QString findFirstIf(QStringList &parts, const QString &before) const
	{
		while (!parts.isEmpty() && parts.first().compare(before, Qt::CaseInsensitive))
			parts.removeFirst();

		if (!parts.isEmpty())
			parts.removeFirst();

		if (!parts.isEmpty())
			return parts.takeFirst();
		return QString();
	}
#endif

	QStringList getCssFilesByName(pls::IOBSThemeAPIPtr theme, const QString &name, const QStringList &cssNames) const
	{
		if (auto iter = m_names.find(name); iter == m_names.end())
			return QStringList();
		else if (auto &file = iter.value().first; file)
			return getCssFiles(theme, file("resources/css"), cssNames);
		return QStringList();
	}
	QStringList getCssFiles(pls::IOBSThemeAPIPtr theme, const QString &cssRootDir, const QStringList &cssNames) const
	{
		auto themeName = theme->name();
		auto isPrism = theme->isPrism();
		auto cssDirName = pls_theme_resource_dir();

		QStringList cssFiles;
		for (const auto &cssName : cssNames)
			if (auto cssFile = getCssFile(themeName, cssRootDir, cssDirName, cssName, isPrism); !cssFile.isEmpty())
				cssFiles.prepend(cssFile);
		return cssFiles;
	}
	QString getCssFile(const QString &themeName, const QString &cssRootDir, const QString &cssDirName, const QString &cssName, bool isPrism) const
	{
		auto firstCssDirName = isPrism ? QStringLiteral("Prism") : themeName;
		auto cssFile = getCssFile(cssRootDir + '/' + firstCssDirName + '/' + cssName);
		if (cssFile.isEmpty() && (firstCssDirName != cssDirName))
			cssFile = getCssFile(cssRootDir + '/' + cssDirName + '/' + cssName);
		if (cssFile.isEmpty())
			cssFile = getCssFile(cssRootDir + QStringLiteral("/Common/") + cssName);
		return cssFile;
	}
	QString getCssFile(const QString &cssFile) const
	{
		if (auto css = cssFile + QStringLiteral(".css"); QFileInfo(css).isFile())
			return css;
		return QString();
	}
	QString loadCss(pls::IOBSThemeAPIPtr theme, const pls::CssList &cssList, const QStringList &commonCss) const
	{
		if (cssList.isEmpty() && commonCss.isEmpty())
			return QString();

		QStringList cssFiles;
		if (!commonCss.isEmpty())
			cssFiles.append(getCssFilesByName(theme, QStringLiteral("libprism"), commonCss));
		for (const auto css : cssList)
			cssFiles.append(getCssFilesByName(theme, css.name, css.cssNames));

		QStringList css;
		for (const auto &cssFile : cssFiles)
			css.append(QString::fromUtf8(pls_remove_utf8_bom(pls_read_data(cssFile))));

		if (!css.isEmpty())
			return theme->prepareCSS(css);
		return QString();
	}
};
}

void common_css_add_watched_dir()
{
	pls_common_css()->addName(QStringLiteral("libprism"), [](const char *name) { return pls_get_app_data_path_pn(QStringLiteral("/libprism/") + name); });
}

LIBPRISM_API pls::ICommonCSS *pls_common_css()
{
	return CommonCSSImpl::instance();
}
LIBPRISM_API void pls_set_widget_css(QWidget *widget, const pls::CssList &cssList, const QStringList &commonCss)
{
	widget->setProperty(COMMON_CSS_PROPERTY_NAME, commonCss);
	widget->setProperty(CSSLIST_PROPERTY_NAME, CommonCSSImpl::toVariantHash(cssList));

	auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	auto impl = CommonCSSImpl::instance();
	for (const auto &css : cssList)
		impl->add(css.name, widget);
	impl->update(widget, theme);
}

LIBPRISM_API QString pls_theme_get_id()
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->id();
	return QString();
}
LIBPRISM_API QString pls_theme_get_name()
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->name();
	return QString();
}
LIBPRISM_API bool pls_theme_is_dark()
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->isDark();
	return false;
}
LIBPRISM_API bool pls_theme_is_light()
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->isLight();
	return false;
}
LIBPRISM_API bool pls_theme_is_prism()
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->isPrism();
	return false;
}
LIBPRISM_API QColor pls_theme_get_color(const QString &var, const QColor &defval)
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->color(var, defval);
	return defval;
}
LIBPRISM_API int pls_theme_get_integer(const QString &var, int defval)
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->integer(var, defval);
	return defval;
}
LIBPRISM_API double pls_theme_get_number(const QString &var, double defval)
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->number(var, defval);
	return defval;
}
LIBPRISM_API QString pls_theme_get_string(const QString &var, const QString &defval)
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->string(var, defval);
	return defval;
}
LIBPRISM_API QString pls_theme_prepare_css(const QString &css)
{
	return pls_theme_prepare_css(QStringList{css});
}
LIBPRISM_API QString pls_theme_prepare_css(const QStringList &css)
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return theme->prepareCSS(css);
	return QString();
}
LIBPRISM_API QString pls_theme_fill(const QString &text)
{
	return pls_theme_prepare_css(QStringList{text});
}
