// shots.cpp - a maintainer check, not for players: `UCMRLauncher --screenshots <folder>` saves the window as PNG files
// for every game and tab (plus an open list, the controller outline and a message box), at 1180 x 940, without showing
// the window. It compares two builds of the window pixel by pixel. Run it on a test copy of the launcher
// (UNCHARTED_LAUNCHER_ROOT) with its own empty settings: it clicks through the tabs as a player would.
#include "shots.h"
#include "theme.h"

#include "backend.h"
#include "navigator.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>

#include <cstdio>
#include <deque>
#include <functional>
#include <memory>

namespace {

struct Run {
    QQuickWindow *window = nullptr;
    Backend *backend = nullptr;
    Navigator *navigator = nullptr;
    QString dir;
    std::deque<std::pair<int, std::function<void()>>> steps;   // wait (ms), then do

    void save(const QString &name)
    {
        const QImage image = window->grabWindow();
        image.save(QDir(dir).filePath(name + ".png"));
        dump(name);
        std::printf("screenshot %s %dx%d\n", qPrintable(name), image.width(), image.height());
        std::fflush(stdout);
    }
    // every shown item's place in the window (and a text's words): two builds compared item by item
    void dump(const QString &name)
    {
        QFile f(QDir(dir).filePath(name + ".txt"));
        if (!f.open(QIODevice::WriteOnly))
            return;
        std::function<void(QQuickItem *, int)> walk = [&](QQuickItem *item, int depth) {
            if (!item->isVisible())
                return;
            const QRectF r(item->mapToScene(QPointF(0, 0)), item->size());
            const QString t = item->property("text").toString().left(30);
            f.write(QString("%1%2 %3,%4 %5x%6 %7\n").arg(QString(depth, QLatin1Char(' ')))
                        .arg(QString::fromLatin1(item->metaObject()->className()).section('_', 0, 0))
                        .arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()).arg(t).toUtf8());
            for (QQuickItem *child : item->childItems())
                walk(child, depth + 1);
        };
        walk(window->contentItem()->parentItem() ? window->contentItem()->parentItem() : window->contentItem(), 0);
    }
    void go()
    {
        if (steps.empty())
            return;
        auto step = steps.front();
        steps.pop_front();
        QTimer::singleShot(step.first, window, [this, step] {
            step.second();
            go();
        });
    }
};

// the first shown item (depth first) with a property of that name: a list box (navCount)
QQuickItem *findWith(QQuickItem *item, const char *name)
{
    if (!item->isVisible())
        return nullptr;
    if (item->property(name).isValid())
        return item;
    for (QQuickItem *child : item->childItems())
        if (QQuickItem *found = findWith(child, name))
            return found;
    return nullptr;
}

void click(QQuickWindow *window, QPointF at)
{
    QMouseEvent press(QEvent::MouseButtonPress, at, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(window, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, at, at, window->mapToGlobal(at), Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QCoreApplication::sendEvent(window, &release);
}

QString keyOf(const QVariant &v, const char *key)
{
    return v.toMap().value(key).toString();
}

// the steps for one tab of the shown game: the page, an open list, the controller outline
void tabSteps(Run &r, const QString &game, const QString &name, std::deque<std::pair<int, std::function<void()>>> &out)
{
    const QString base = game + "-" + name;
    out.push_back({0, [&r, name] { r.backend->showTab(name); }});
    out.push_back({1200, [&r, base] { r.save(base); }});
    out.push_back({0, [&r] {
        if (QQuickItem *box = findWith(r.window->contentItem(), "navCount")) {
            const QPointF c = box->mapToScene(QPointF(box->width() / 2, box->height() / 2));
            if (c.y() > 0 && c.y() < r.window->height() - 120)
                click(r.window, c);
        }
    }});
    out.push_back({600, [&r, base] {
        if (findWith(r.window->contentItem(), "navCount"))
            r.save(base + "-list");
    }});
    out.push_back({0, [&r] { click(r.window, QPointF(120, r.window->height() - 170)); }});   // outside the list: it closes
    out.push_back({300, [&r] {   // a text box being typed in
        if (QQuickItem *input = findWith(r.window->contentItem(), "echoMode"))
            input->forceActiveFocus();
    }});
    out.push_back({400, [&r, base] {
        if (QQuickItem *input = findWith(r.window->contentItem(), "echoMode"); input && input->hasActiveFocus()) {
            r.save(base + "-entry");
            r.window->contentItem()->forceActiveFocus();
        }
    }});
    for (int i = 0; i < 4; ++i)
        out.push_back({i ? 100 : 400, [&r] { r.navigator->act("down"); }});
    out.push_back({600, [&r, base] { r.save(base + "-focus"); }});
    out.push_back({0, [&r] { click(r.window, QPointF(120, r.window->height() - 170)); }});   // the mouse: the outline goes
    if (name == "u3mp" || name == "multiplayer" || name == "tlou_mp")   // the tab's own sections, one picture each
        for (const char *section : {"import", "account", "crossplay", "storage"}) {
            const QString id = QStringLiteral("native:%1:section:%2").arg(name, QLatin1String(section));
            out.push_back({0, [&r, name, id] {   // the clicks above can have opened another tab in a small window
                r.backend->showTab(name);
                r.backend->act(id, "button");
            }});
            out.push_back({900, [&r, base, section] { r.save(base + "-" + section); }});
        }
}

} // namespace

void startScreenshots(QQuickWindow *window, Backend *backend, Navigator *navigator, const QString &dir)
{
    QDir().mkpath(dir);
    auto *run = new Run;
    run->window = window;
    run->backend = backend;
    run->navigator = navigator;
    run->dir = dir;
    window->setVisible(false);
    window->resize(qEnvironmentVariableIntValue("UCMR_SHOT_W") > 0 ? qEnvironmentVariableIntValue("UCMR_SHOT_W") : theme::windowWidth,
                   qEnvironmentVariableIntValue("UCMR_SHOT_H") > 0 ? qEnvironmentVariableIntValue("UCMR_SHOT_H") : 776);
    auto plan = [run] {
        Run &r = *run;
        r.steps.push_back({2500, [&r] { r.save("start"); }});   // the first model and the background picture first
        // UCMR_SHOT_GAMES / UCMR_SHOT_TABS (comma lists, e.g. "u2" / "multiplayer"): only those, for a quick check
        const QStringList onlyGames = qEnvironmentVariable("UCMR_SHOT_GAMES").split(QLatin1Char(','), Qt::SkipEmptyParts);
        const QStringList onlyTabs = qEnvironmentVariable("UCMR_SHOT_TABS").split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QVariant &game : r.backend->chrome().value("games").toList()) {
            const QString key = keyOf(game, "key");
            if (!onlyGames.isEmpty() && !onlyGames.contains(key))
                continue;
            r.steps.push_back({0, [&r, key] { r.backend->selectGame(key); }});
            r.steps.push_back({1200, [&r, key, onlyTabs] {   // this game's tabs, then the next game
                std::deque<std::pair<int, std::function<void()>>> more;
                for (const QVariant &tab : r.backend->chrome().value("tabs").toList())
                    if (tab.toMap().value("visible", true).toBool() && (onlyTabs.isEmpty() || onlyTabs.contains(keyOf(tab, "name"))))
                        tabSteps(r, key, keyOf(tab, "name"), more);
                r.steps.insert(r.steps.begin(), more.begin(), more.end());
            }});
        }
        r.steps.push_back({300, [&r] {
            emit r.backend->messageRequested(9999, "yesnocancel", "A question for the screenshots",
                "The launcher asks something here. This text is long enough to wrap over more than one line in the "
                "message box, so the line height shows too.", "Details: a second paragraph.");
        }});
        r.steps.push_back({700, [&r] { r.save("dialog"); }});
        r.steps.push_back({0, [] { QCoreApplication::exit(0); }});
        r.go();
    };
    if (!backend->chrome().value("games").toList().isEmpty()) {   // the first model came already
        QTimer::singleShot(0, plan);
        return;
    }
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = QObject::connect(backend, &Backend::chromeChanged, window, [connection, plan] {
        QObject::disconnect(*connection);
        QTimer::singleShot(0, plan);
    });
}
