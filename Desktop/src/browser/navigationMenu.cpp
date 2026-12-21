#include "browserWindow.hpp"
#include "page.hpp"
#include <QCompleter>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStatusBar>
#include <QStringListModel>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>

namespace lyra::desktop::browser {
namespace {
using Command = Page::Command;
constexpr auto historyKey = "browser/history";
constexpr auto favoritesKey = "browser/bookmarks";
constexpr auto sessionKey = "browser/savedTabs";
bool ordinary(Page *page) {
  return page && !page->isAuthorization() && !page->privateMode &&
         isWebAddress(page->pageUri());
}
QString storedUrl(Page *page) {
  return page->pageUri().toString(QUrl::FullyEncoded | QUrl::RemoveQuery |
                                  QUrl::RemoveFragment);
}
QString zoomKey(Page *page) { return "browser/zoom/" + page->pageUri().host(); }
void refreshSuggestions(BrowserElements &ui) {
  QSettings prefs;
  auto urls = prefs.value(favoritesKey).toStringList() +
              prefs.value(historyKey).toStringList();
  urls.removeDuplicates();
  ui.suggestions->setStringList(urls);
}
void library(BrowserElements &ui, bool favorites) {
  QDialog dialog(ui.window);
  dialog.setWindowTitle(favorites ? QObject::tr("Bookmarks")
                                  : QObject::tr("History"));
  dialog.resize(560, 400);
  auto *layout = new QVBoxLayout(&dialog);
  auto *filter = new QLineEdit;
  filter->setPlaceholderText(QObject::tr("Search addresses"));
  layout->addWidget(filter);
  auto *list = new QListWidget;
  layout->addWidget(list);
  const auto key = favorites ? favoritesKey : historyKey;
  list->addItems(QSettings().value(key).toStringList());
  auto *buttons = new QDialogButtonBox;
  layout->addWidget(buttons);
  auto add = [&](QString label, auto fn) {
    QObject::connect(buttons->addButton(label, QDialogButtonBox::ActionRole),
                     &QPushButton::clicked, &dialog, fn);
  };
  auto save = [&] {
    QStringList addresses;
    for (int i = 0; i < list->count(); ++i)
      addresses.append(list->item(i)->text());
    QSettings().setValue(key, addresses);
    refreshSuggestions(ui);
  };
  QObject::connect(
      filter, &QLineEdit::textChanged, &dialog, [list](const QString &query) {
        for (int i = 0; i < list->count(); ++i)
          list->item(i)->setHidden(
              !list->item(i)->text().contains(query, Qt::CaseInsensitive));
      });
  QObject::connect(list, &QListWidget::itemActivated, &dialog,
                   &QDialog::accept);
  add(QObject::tr("Open"), [&] {
    if (list->currentItem())
      dialog.accept();
  });
  add(QObject::tr("Remove"), [&] {
    delete list->takeItem(list->currentRow());
    save();
  });
  if (!favorites)
    add(QObject::tr("Clear"), [&] {
      if (QMessageBox::question(&dialog, QObject::tr("History"),
                                QObject::tr("Clear browsing history?")) ==
          QMessageBox::Yes) {
        list->clear();
        ui.closed.clear();
        save();
      }
    });
  else {
    add(QObject::tr("Import"), [&] {
      QFile file(QFileDialog::getOpenFileName(
          &dialog, QObject::tr("Import URLs (one per line)")));
      if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return;
      while (!file.atEnd() && list->count() < 5000) {
        auto url =
            QUrl::fromEncoded(file.readLine().trimmed(), QUrl::StrictMode);
        const auto text = url.toString(QUrl::FullyEncoded);
        if (isWebAddress(url) &&
            list->findItems(text, Qt::MatchExactly).isEmpty())
          list->addItem(text);
      }
      save();
    });
    add(QObject::tr("Export"), [&] {
      QSaveFile file(QFileDialog::getSaveFileName(
          &dialog, QObject::tr("Export URLs"), "bookmarks.txt"));
      if (file.fileName().isEmpty())
        return;
      if (file.open(QIODevice::WriteOnly)) {
        for (int i = 0; i < list->count(); ++i)
          file.write(list->item(i)->text().toUtf8() + "\n");
        if (file.commit())
          return;
      }
      QMessageBox::warning(&dialog, QObject::tr("Export failed"),
                           file.errorString());
    });
  }
  if (dialog.exec() == QDialog::Accepted && list->currentItem() &&
      !list->currentItem()->isHidden()) {
    QUrl url(list->currentItem()->text());
    if (isWebAddress(url))
      ui.navigation->open(url);
  }
}
} // namespace

void BrowserNavigation::setupMenu(QToolBar *bar) {
  auto &ui = reflected.wrapped_object();
  ui.suggestions = new QStringListModel(this);
  refreshSuggestions(ui);
  auto *completer = new QCompleter(ui.suggestions, this);
  completer->setFilterMode(Qt::MatchContains);
  completer->setCaseSensitivity(Qt::CaseInsensitive);
  ui.address->setCompleter(completer);
  ui.options = bar->addAction(symbolIcon(Symbol::Tools), tr("Browser menu"));
  ui.options->setObjectName("browserOptions");
  ui.menu = new QMenu(bar);
  ui.options->setMenu(ui.menu);
  if (auto *button =
          qobject_cast<QToolButton *>(bar->widgetForAction(ui.options)))
    button->setPopupMode(QToolButton::InstantPopup);
  connect(ui.menu, &QMenu::aboutToShow, this, [this] { reflected.onMenu(); });
  auto bind = [&](QString name, QKeySequence key) {
    auto *action = new QAction(ui.window);
    action->setShortcut(key);
    action->setObjectName(name);
    ui.shortcuts.append(action);
    ui.window->addAction(action);
    connect(action, &QAction::triggered, this,
            [this, name] { reflected.command(name); });
  };
#ifdef Q_OS_ANDROID
  bind("androidBack", QKeySequence(Qt::Key_Back));
#endif
  bind("find", QKeySequence::Find);
  bind("next", QKeySequence::FindNext);
  bind("previous", QKeySequence::FindPrevious);
  bind("zoomIn", QKeySequence::ZoomIn);
  bind("zoomIn", QKeySequence("Ctrl+="));
  bind("zoomOut", QKeySequence::ZoomOut);
  bind("resetZoom", QKeySequence("Ctrl+0"));
  bind("reopen", QKeySequence("Ctrl+Shift+T"));
  bind("bookmark", QKeySequence("Ctrl+D"));
  bind("history", QKeySequence("Ctrl+H"));
  bind("print", QKeySequence::Print);
  bind("source", QKeySequence("Ctrl+U"));
  bind("inspect", QKeySequence("F12"));
}

void BrowserElements::onMenu() {
  menu->clear();
  auto *page = active.data();
  if (!page)
    return;
  auto add = [&](QString id, QString text, bool enabled = true) {
    auto *action = menu->addAction(text);
    action->setObjectName(id);
    action->setEnabled(enabled);
    for (auto *item : shortcuts)
      if (item->objectName() == id) {
        action->setText(text + "\t" +
                        item->shortcut().toString(QKeySequence::NativeText));
        break;
      }
    QObject::connect(action, &QAction::triggered, navigation,
                     [nav = navigation, id] { nav->reflected.command(id); });
  };
  if (page->supports(Command::Find))
    add("find", QObject::tr("Find in page"));
  if (page->supports(Command::Zoom)) {
    add("zoomIn", QObject::tr("Zoom in"));
    add("zoomOut", QObject::tr("Zoom out"));
    add("resetZoom",
        QObject::tr("Reset zoom (%1%)").arg(qRound(page->zoom * 100)));
  }
  menu->addSeparator();
  add("bookmark", QObject::tr("Bookmark this page"), ordinary(page));
  add("bookmarks", QObject::tr("Bookmarks"));
  add("history", QObject::tr("History"));
  add("duplicate", QObject::tr("Duplicate tab"),
      !page->isAuthorization() && isWebAddress(page->pageUri()));
  add("pin", page->pinned ? QObject::tr("Unpin tab") : QObject::tr("Pin tab"),
      !page->isAuthorization());
  add("reopen", QObject::tr("Reopen closed tab"), !closed.isEmpty());
  add("closeOthers", QObject::tr("Close other unpinned web tabs"));
#ifndef LYRALAB_USE_WEBVIEW
  add("private", QObject::tr("New isolated tab"));
#endif
  add("saveTabs", QObject::tr("Save web tabs"));
  add("restore", QObject::tr("Restore saved tabs"),
      QSettings().contains(sessionKey));
  add("forget", QObject::tr("Forget saved tabs"),
      QSettings().contains(sessionKey));
  menu->addSeparator();
  if (page->supports(Command::Mute))
    add("mute",
        page->muted ? QObject::tr("Unmute tab") : QObject::tr("Mute tab"));
  if (page->supports(Command::Print))
    add("print", QObject::tr("Print"));
  if (page->supports(Command::Pdf))
    add("pdf", QObject::tr("Save as PDF"));
  if (page->supports(Command::Source))
    add("source", QObject::tr("Page source"));
  if (page->supports(Command::Inspect))
    add("inspect", QObject::tr("Developer tools"));
  if (page->supports(Command::ClearData))
    add("clear", QObject::tr("Clear browsing data…"));
  menu->addSeparator();
  add("pause", page->automationPaused() ? QObject::tr("Resume page tools")
                                        : QObject::tr("Take control of page"));
  add("cancel", QObject::tr("Cancel page actions"));
}

void BrowserElements::onVisited(Page *page) {
  if (!ordinary(page) || !page->loaded ||
      page->property("visitedUrl").toUrl() == page->pageUri())
    return;
  page->setProperty("visitedUrl", page->pageUri());
  QSettings prefs;
  auto urls = prefs.value(historyKey).toStringList();
  const auto value = storedUrl(page);
  urls.removeAll(value);
  urls.prepend(value);
  prefs.setValue(historyKey, urls.mid(0, 500));
  refreshSuggestions(*this);
  page->zoom = qBound(.5, prefs.value(zoomKey(page), 1.).toDouble(), 3.);
  if (page->supports(Command::Zoom))
    page->perform(Command::Zoom, {});
}

void BrowserElements::onClosed(Page *page) {
  if (ordinary(page)) {
    closed.prepend(page->pageUri().toString(QUrl::FullyEncoded));
    if (closed.size() > 25)
      closed.removeLast();
  }
}

void BrowserElements::onFind(bool backward) {
  if (active && finder)
    active->perform(backward ? Command::FindPrevious : Command::Find,
                    search->text());
}

void BrowserElements::onFullscreen(Page *page, bool enabled) {
  if (enabled && page == active && !fullscreen) {
    fullscreen = page;
    previousState = window->windowState();
    window->showFullScreen();
    auto *exit = new QAction(page);
    exit->setObjectName("exitWebFullscreen");
    exit->setShortcut(QKeySequence(Qt::Key_Escape));
    window->addAction(exit);
    QObject::connect(exit, &QAction::triggered, page,
                     [page] { page->perform(Command::ExitFullscreen, {}); });
  } else if (!enabled && fullscreen == page) {
    fullscreen.clear();
    window->setWindowState(previousState);
    if (auto *exit = page->findChild<QAction *>("exitWebFullscreen")) {
      window->removeAction(exit);
      exit->deleteLater();
    }
  }
}

void BrowserElements::command(QString name) {
  if (name == "reopen") {
    if (!closed.isEmpty())
      navigation->open(QUrl(closed.takeFirst()));
    return;
  }
  auto *page = active.data();
  if (!page || page != window->currentPage())
    return;
  if (name == "androidBack") {
    if (window->isPagePickerVisible())
      window->showPagePicker(false);
    else if (page->canGoBack)
      navigation->reflected.goBack();
    else
      navigation->reflected.closeTab(tabs->currentIndex());
    return;
  }
  if (name == "find" || name == "next" || name == "previous") {
    if (!page->supports(Command::Find))
      return;
    if (!finder) {
      finder = new QDialog(window, Qt::Tool);
      finder->setWindowTitle(QObject::tr("Find in page"));
      finder->setAttribute(Qt::WA_DeleteOnClose);
      auto *row = new QHBoxLayout(finder);
      search = new QLineEdit;
      matches = new QLabel;
      row->addWidget(search);
      row->addWidget(matches);
      for (bool prev : {true, false}) {
        auto *button = new QPushButton(prev ? QObject::tr("Previous")
                                            : QObject::tr("Next"));
        button->setAutoDefault(false);
        QObject::connect(
            button, &QPushButton::clicked, finder,
            [nav = navigation, prev] { nav->reflected.onFind(prev); });
        row->addWidget(button);
      }
      QObject::connect(search, &QLineEdit::returnPressed, finder,
                       [nav = navigation] { nav->reflected.onFind(false); });
      QObject::connect(search, &QLineEdit::textChanged, finder,
                       [nav = navigation] { nav->reflected.onFind(false); });
      QObject::connect(finder, &QDialog::finished, page,
                       [page, nav = QPointer(navigation)] {
                         page->perform(Command::Find, {});
                         if (nav)
                           nav->reflected.wrapped_object().finder.clear();
                       });
    }
    finder->show();
    finder->raise();
    finder->activateWindow();
    if (name == "find") {
      search->setFocus();
      search->selectAll();
    } else
      navigation->reflected.onFind(name == "previous");
  } else if (name == "zoomIn" || name == "zoomOut" || name == "resetZoom") {
    page->zoom =
        name == "resetZoom"
            ? 1.
            : qBound(.5, page->zoom + (name == "zoomIn" ? .1 : -.1), 3.);
    if (ordinary(page))
      QSettings().setValue(zoomKey(page), page->zoom);
    page->perform(Command::Zoom, {});
  } else if (name == "pause") {
    page->pauseAutomation(!page->automationPaused());
    emit page->changed();
  } else if (name == "cancel")
    page->cancelActions();
  else if (name == "pin") {
    if (page->isAuthorization())
      return;
    page->pinned = !page->pinned;
    if (page->pinned)
      tabs->tabBar()->moveTab(tabs->currentIndex(), 0);
    emit page->changed();
  } else if (name == "closeOthers") {
    for (auto id : window->pageIds()) {
      auto *other = qobject_cast<Page *>(window->findPage(id));
      if (other && other != page && !other->pinned &&
          !other->isAuthorization() && !window->closePage(id))
        break;
    }
  } else if (name == "private" || name == "duplicate") {
    if (name == "duplicate" &&
        (page->isAuthorization() || !isWebAddress(page->pageUri())))
      return;
    auto url = page->pageUri();
    auto *next = name == "private" ? page->privateTab() : page->relatedTab();
    if (next && window->addPage(std::unique_ptr<Page>(next))) {
      if (name == "duplicate")
        navigation->reflected.navigate(url);
      else
        navigation->focusAddress();
    }
  } else if (name == "bookmark" && ordinary(page)) {
    QSettings prefs;
    auto urls = prefs.value(favoritesKey).toStringList();
    const auto value = page->pageUri().toString(QUrl::FullyEncoded);
    urls.removeAll(value);
    urls.prepend(value);
    prefs.setValue(favoritesKey, urls);
    refreshSuggestions(*this);
    window->statusBar()->showMessage(QObject::tr("Bookmark saved"), 2500);
  } else if (name == "bookmarks" || name == "history")
    library(*this, name == "bookmarks");
  else if (name == "saveTabs") {
    QVariantList saved;
    for (auto id : window->pageIds()) {
      auto *tab = qobject_cast<Page *>(window->findPage(id));
      if (ordinary(tab))
        saved.append(QVariantMap{{"url", storedUrl(tab)},
                                 {"pinned", tab->pinned},
                                 {"current", tab == page},
                                 {"scroll", tab->property("scroll")}});
    }
    if (!saved.isEmpty()) {
      QSettings().setValue(sessionKey, saved);
      window->statusBar()->showMessage(
          QObject::tr("Saved %1 web tabs").arg(saved.size()), 2500);
    }
  } else if (name == "forget") {
    QSettings().remove(sessionKey);
  } else if (name == "restore") {
    PageId select = 0;
    for (const auto &v : QSettings().value(sessionKey).toList()) {
      auto entry = v.toMap();
      QUrl url(entry["url"].toString());
      if (!isWebAddress(url))
        continue;
      auto id = window->createPage(PageType::Web);
      if (auto *tab = qobject_cast<Page *>(window->findPage(id))) {
        tab->pinned = entry["pinned"].toBool();
        tab->setProperty("restoreScroll", entry["scroll"]);
        tab->requestPageUri(url);
        if (entry["current"].toBool())
          select = id;
      }
    }
    if (select)
      window->activatePage(select);
  } else if (name == "clear") {
    if (QMessageBox::question(
            window, QObject::tr("Clear browsing data"),
            QObject::tr(
                "Clear cookies and supported cache and permission data for all "
                "tabs sharing this profile? This may sign you out."),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No) == QMessageBox::Yes &&
        active == page)
      page->perform(Command::ClearData, {});
  } else {
    static const QHash<QString, Command> commands{
        {"mute", Command::Mute},
        {"print", Command::Print},
        {"pdf", Command::Pdf},
        {"source", Command::Source},
        {"inspect", Command::Inspect}};
    if (commands.contains(name) && page->supports(commands[name]))
      page->perform(commands[name], {});
  }
}
} // namespace lyra::desktop::browser
