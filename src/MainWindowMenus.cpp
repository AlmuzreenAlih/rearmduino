// MainWindow: menu bar, sketch file handling, edit commands, keyboard shortcuts
// and preferences. Everything that needs a scan or a subprocess (Examples,
// Board, Port, Open Recent) is filled only when its menu opens.

#include "MainWindow.h"
#include "ArduinoLexer.h"
#include "ManualControl.h"
#include "Portable.h"
#include "PortableBuilder.h"
#include "UsbDrivers.h"
#include "SerialCommandGuide.h"
#include "SerialMonitor.h"
#include "PortComboBox.h"
#include "SettingsDialogs.h"
#include "EditorOps.h"
#include "FindBar.h"
#include "SymbolFinder.h"
#ifdef MYIDE_ACTIVATION
#include "Activation.h"
#endif

#include <Qsci/qscicommand.h>
#include <Qsci/qscicommandset.h>
#include <Qsci/qsciglobal.h>
#include <Qsci/qsciscintilla.h>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCollator>
#include <QComboBox>
#include <QDate>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QLocale>
#include <QMap>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QStandardPaths>
#include <QStatusBar>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {
enum EditOp { Undo, Redo, Cut, Copy, Paste, SelectAll };
constexpr int kMaxRecent = 10;
constexpr int FqbnRole = Qt::UserRole;
constexpr int PortAddressRole = Qt::UserRole + 1;
const char kReferenceUrl[] = "https://www.arduino.cc/reference/en/";

bool copyDir(const QString &from, const QString &to)
{
    const QDir src(from);
    if (!src.exists() || !QDir().mkpath(to))
        return false;
    for (const QFileInfo &fi : src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        const QString dst = QDir(to).filePath(fi.fileName());
        if (fi.isDir()) {
            if (!copyDir(fi.filePath(), dst))
                return false;
        } else {
            QFile::remove(dst);
            if (!QFile::copy(fi.filePath(), dst))
                return false;
        }
    }
    return true;
}

// arduino-cli's rule: letters, digits, _ - . ; must not start with - or . ; max 63.
bool validSketchName(const QString &name)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9_.-]{0,62}$"));
    return re.match(name).hasMatch();
}

// QMenu::clear() deletes actions but not submenus/action groups parented to the menu.
void clearMenu(QMenu *menu)
{
    menu->clear();
    for (QObject *child : menu->children()) {
        if (qobject_cast<QMenu *>(child) || qobject_cast<QActionGroup *>(child))
            child->deleteLater();
    }
}

QAction *addDisabled(QMenu *menu, const QString &text)
{
    QAction *a = menu->addAction(text);
    a->setEnabled(false);
    return a;
}
}

// ---------------------------------------------------------------------------
// Menu bar
// ---------------------------------------------------------------------------

void MainWindow::setupMenus()
{
    QMenuBar *bar = menuBar();
    const auto key = [](int k) { return QKeySequence(k); };

    // File
    QMenu *file = bar->addMenu(tr("&File"));
    registerAction(file->addAction(tr("&New Sketch"), this, &MainWindow::newSketch), "file.new", key(Qt::CTRL | Qt::Key_N));
    registerAction(file->addAction(tr("&Open..."), this, &MainWindow::openSketch), "file.open", key(Qt::CTRL | Qt::Key_O));
    m_recentMenu = file->addMenu(tr("Open &Recent"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::populateRecentMenu);
    m_examplesMenu = file->addMenu(tr("&Examples"));
    connect(m_examplesMenu, &QMenu::aboutToShow, this, &MainWindow::populateExamplesMenu);
    file->addSeparator();
    registerAction(file->addAction(tr("&Save"), this, [this] { save(); }), "file.save", key(Qt::CTRL | Qt::Key_S));
    registerAction(file->addAction(tr("Save &As..."), this, [this] { saveAs(); }), "file.saveAs",
                   key(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    file->addSeparator();
    registerAction(file->addAction(tr("&Preferences..."), this, &MainWindow::showPreferences), "file.preferences",
                   key(Qt::CTRL | Qt::Key_Comma));
    registerAction(file->addAction(tr("Advanced Se&ttings..."), this, [this] { showAdvancedSettings(0); }),
                   "file.advancedSettings", QKeySequence());
    file->addSeparator();
    registerAction(file->addAction(tr("&Quit"), this, &QWidget::close), "file.quit", key(Qt::CTRL | Qt::Key_Q));

    // Edit
    QMenu *edit = bar->addMenu(tr("&Edit"));
    registerAction(edit->addAction(tr("&Undo"), this, [this] { editCommand(Undo); }), "edit.undo", key(Qt::CTRL | Qt::Key_Z));
    registerAction(edit->addAction(tr("&Redo"), this, [this] { editCommand(Redo); }), "edit.redo", QKeySequence(QKeySequence::Redo));
    edit->addSeparator();
    registerAction(edit->addAction(tr("Cu&t"), this, [this] { editCommand(Cut); }), "edit.cut", key(Qt::CTRL | Qt::Key_X));
    registerAction(edit->addAction(tr("&Copy"), this, [this] { editCommand(Copy); }), "edit.copy", key(Qt::CTRL | Qt::Key_C));
    registerAction(edit->addAction(tr("&Paste"), this, [this] { editCommand(Paste); }), "edit.paste", key(Qt::CTRL | Qt::Key_V));
    registerAction(edit->addAction(tr("Select &All"), this, [this] { editCommand(SelectAll); }), "edit.selectAll",
                   key(Qt::CTRL | Qt::Key_A));
    registerAction(edit->addAction(tr("Add Next &Occurrence"), this, &MainWindow::addNextOccurrence),
                   "edit.addNextOccurrence", key(Qt::CTRL | Qt::Key_D));
    edit->addSeparator();
    registerAction(edit->addAction(tr("Comment/Uncomment"), this, &MainWindow::toggleComment), "edit.toggleComment",
                   key(Qt::CTRL | Qt::Key_Slash));
    edit->addSeparator();
    registerAction(edit->addAction(tr("&Find..."), this, &MainWindow::find), "edit.find", key(Qt::CTRL | Qt::Key_F));
    registerAction(edit->addAction(tr("&Replace..."), this, &MainWindow::replace), "edit.replace", key(Qt::CTRL | Qt::Key_H));
    registerAction(edit->addAction(tr("Find &Next"), this, [this] { findNext(true); }), "edit.findNext", key(Qt::Key_F3));
    registerAction(edit->addAction(tr("Find Pre&vious"), this, [this] { findNext(false); }), "edit.findPrevious",
                   key(Qt::SHIFT | Qt::Key_F3));
    registerAction(edit->addAction(tr("&Go to Line..."), this, &MainWindow::goToLine), "edit.goToLine",
                   key(Qt::CTRL | Qt::Key_L));
    registerAction(edit->addAction(tr("Go to &Definition"), this, &MainWindow::goToDefinition), "edit.goToDefinition",
                   key(Qt::Key_F12));

    // Sketch (Verify/Upload are the toolbar actions)
    QMenu *sketch = bar->addMenu(tr("&Sketch"));
    sketch->addAction(m_verifyAction);
    registerAction(m_verifyAction, "sketch.verify", key(Qt::CTRL | Qt::Key_R));
    sketch->addAction(m_uploadAction);
    registerAction(m_uploadAction, "sketch.upload", key(Qt::CTRL | Qt::Key_U));
    sketch->addSeparator();
    registerAction(sketch->addAction(tr("Show Sketch &Folder"), this, &MainWindow::showSketchFolder), "sketch.showFolder",
                   key(Qt::CTRL | Qt::Key_K));

    // Tools
    QMenu *tools = bar->addMenu(tr("&Tools"));
    m_boardMenu = tools->addMenu(tr("&Board"));
    connect(m_boardMenu, &QMenu::aboutToShow, this, &MainWindow::populateBoardMenu);
    m_portMenu = tools->addMenu(tr("&Port"));
    connect(m_portMenu, &QMenu::aboutToShow, this, [this] {
        scanPorts();          // refreshed in onPortsScanned() while the menu is open
        populatePortMenu();
    });
    tools->addSeparator();
    tools->addAction(m_serialAction);
    registerAction(m_serialAction, "tools.serialMonitor", key(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
    if (UsbDrivers::canRestartPorts())
        registerAction(tools->addAction(tr("Restart &USB Device..."), this, &MainWindow::restartUsbDevice),
                       "tools.restartUsb", QKeySequence());
    if (UsbDrivers::supported()) {   // Windows: drivers and the portable folder
        tools->addSeparator();
        registerAction(tools->addAction(tr("Check USB &Drivers..."), this, [this] { checkUsbDrivers(true); }),
                       "tools.checkDrivers", QKeySequence());
        registerAction(tools->addAction(tr("Create Portable &Version..."), this, &MainWindow::showPortableBuilder),
                       "tools.portable", QKeySequence());
    }
    for (QAction *a : {m_verifyAction, m_uploadAction, m_serialAction})
        a->setIconVisibleInMenu(false);   // icons are colored for the toolbar buttons

    // View
    QMenu *view = bar->addMenu(tr("&View"));
    auto *group = new QActionGroup(this);
    m_darkThemeAction = view->addAction(tr("Dark Theme"));
    m_lightThemeAction = view->addAction(tr("Light Theme"));
    for (QAction *a : {m_darkThemeAction, m_lightThemeAction}) {
        a->setCheckable(true);
        group->addAction(a);
    }
    connect(m_darkThemeAction, &QAction::triggered, this, [this] { applyTheme(Theme::Mode::Dark); });
    connect(m_lightThemeAction, &QAction::triggered, this, [this] { applyTheme(Theme::Mode::Light); });
    registerAction(m_darkThemeAction, "view.darkTheme", QKeySequence());
    registerAction(m_lightThemeAction, "view.lightTheme", QKeySequence());

    // Help
    QMenu *help = bar->addMenu(tr("&Help"));
    registerAction(help->addAction(tr("Arduino &Reference"), this,
                                   [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kReferenceUrl))); }),
                   "help.reference", QKeySequence());
    registerAction(help->addAction(tr("&Keyboard Shortcuts..."), this, [this] { showAdvancedSettings(0); }),
                   "help.keyboardShortcuts", QKeySequence());
    help->addSeparator();
    registerAction(help->addAction(tr("&About REARMduino"), this, &MainWindow::showAbout), "help.about", QKeySequence());
}

QAction *MainWindow::registerAction(QAction *action, const char *id, const QKeySequence &defaultKey)
{
    action->setObjectName(QString::fromLatin1(id));
    action->setProperty("defaultShortcut", defaultKey);
    if (!action->property("baseToolTip").isValid())
        action->setProperty("baseToolTip", action->toolTip());
    addAction(action);   // shortcut works window-wide
    m_shortcutActions.append(action);
    return action;
}

// Default shortcuts, overridden by Advanced Settings ("shortcuts/<id>").
void MainWindow::applyShortcuts()
{
    QSettings settings;
    m_shortcutKeys.clear();
    for (QAction *a : m_shortcutActions) {
        const QString settingsKey = QStringLiteral("shortcuts/") + a->objectName();
        const QKeySequence k = settings.contains(settingsKey)
            ? QKeySequence(settings.value(settingsKey).toString(), QKeySequence::PortableText)
            : a->property("defaultShortcut").value<QKeySequence>();
        a->setShortcut(k);
        const QString base = a->property("baseToolTip").toString();
        a->setToolTip(k.isEmpty() ? base : QStringLiteral("%1 (%2)").arg(base, k.toString(QKeySequence::NativeText)));

        if (!k.isEmpty())
            m_shortcutKeys.insert(k[0]);
    }
    for (QsciScintilla *editor : editors())
        clearEditorBindings(editor);
}

// QScintilla binds keys of its own (Ctrl+U lowercase, Ctrl+L cut line,
// Ctrl+/ word part, ...) and would swallow them before the menu shortcut.
// Called for every editor tab, including ones opened later.
void MainWindow::clearEditorBindings(QsciScintilla *editor)
{
    for (QsciCommand *c : editor->standardCommands()->commands()) {
        if (m_shortcutKeys.contains(c->key()))
            c->setKey(0);
        if (m_shortcutKeys.contains(c->alternateKey()))
            c->setAlternateKey(0);
    }
}

// ---------------------------------------------------------------------------
// Dynamic menus
// ---------------------------------------------------------------------------

void MainWindow::populateRecentMenu()
{
    clearMenu(m_recentMenu);
    const QStringList recent = QSettings().value(QStringLiteral("recent/sketches")).toStringList();
    // Sketches with the same name in different folders: add the parent folder's name.
    QHash<QString, int> nameCount;
    for (const QString &dir : recent)
        ++nameCount[QFileInfo(dir).fileName().toLower()];
    int shown = 0;
    for (const QString &dir : recent) {
        if (!QFileInfo(dir).isDir())
            continue;
        const QFileInfo info(dir);
        QString text = info.fileName();
        if (nameCount.value(text.toLower()) > 1)
            text += QStringLiteral("  (%1)").arg(QFileInfo(info.absolutePath()).fileName());
        QAction *a = m_recentMenu->addAction(text);
        a->setToolTip(QDir::toNativeSeparators(dir));
        a->setStatusTip(QDir::toNativeSeparators(dir));
        connect(a, &QAction::triggered, this, [this, dir] {
            if (maybeSave())
                openSketchPath(dir, false);
        });
        ++shown;
    }
    if (shown == 0)
        addDisabled(m_recentMenu, tr("No recent sketches"));
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(tr("Clear Recent"), this, [] { QSettings().remove(QStringLiteral("recent/sketches")); });
}

void MainWindow::populateExamplesMenu()
{
    if (!m_examplesFqbn.isEmpty() && m_examplesFqbn == currentFqbn())
        return;   // already filled for this board
    clearMenu(m_examplesMenu);
    addDisabled(m_examplesMenu, tr("Loading examples..."));
    loadExamples();
}

// `lib examples --json`: examples of installed libraries, including the
// libraries bundled with the selected board's core (--fqbn).
void MainWindow::loadExamples()
{
    if (m_examplesProcess)
        return;
    const QString fqbn = currentFqbn();
    QStringList args{QStringLiteral("lib"), QStringLiteral("examples")};
    if (!fqbn.isEmpty())
        args << QStringLiteral("--fqbn") << fqbn;
    m_examplesProcess = startCliJson(args,
        [this, fqbn](const QJsonObject &json) {
            m_examplesFqbn = fqbn;
            onExamplesLoaded(json);
        },
        [this] {
            m_examplesProcess = nullptr;
            if (m_examplesFqbn.isEmpty()) {
                clearMenu(m_examplesMenu);
                addDisabled(m_examplesMenu, tr("Could not load examples (see Output)"));
            }
        });
}

void MainWindow::onExamplesLoaded(const QJsonObject &json)
{
    struct Lib { QString name; QStringList paths; };
    QVector<Lib> forBoard, custom, other;
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);

    for (const QJsonValue &v : json.value(QStringLiteral("examples")).toArray()) {
        const QJsonObject entry = v.toObject();
        const QJsonObject lib = entry.value(QStringLiteral("library")).toObject();
        Lib l;
        l.name = lib.value(QStringLiteral("name")).toString();
        for (const QJsonValue &p : entry.value(QStringLiteral("examples")).toArray())
            l.paths << p.toString();
        if (l.name.isEmpty() || l.paths.isEmpty())
            continue;
        std::sort(l.paths.begin(), l.paths.end(), [&](const QString &a, const QString &b) {
            return collator.compare(QFileInfo(a).fileName(), QFileInfo(b).fileName()) < 0;
        });
        const QString location = lib.value(QStringLiteral("location")).toString();
        if (location == QLatin1String("platform") || location == QLatin1String("ref-platform"))
            forBoard.push_back(l);
        else if (location == QLatin1String("user"))
            custom.push_back(l);
        else
            other.push_back(l);
    }

    clearMenu(m_examplesMenu);
    const auto addSection = [&](const QString &title, QVector<Lib> &libs) {
        if (libs.isEmpty())
            return;
        std::sort(libs.begin(), libs.end(), [&](const Lib &a, const Lib &b) {
            return collator.compare(a.name, b.name) < 0;
        });
        if (!m_examplesMenu->isEmpty())
            m_examplesMenu->addSeparator();
        addDisabled(m_examplesMenu, title);
        for (const Lib &l : libs) {
            QMenu *sub = m_examplesMenu->addMenu(l.name);
            for (const QString &path : l.paths) {
                QAction *a = sub->addAction(QFileInfo(path).fileName());
                connect(a, &QAction::triggered, this, [this, path] { openExample(path); });
            }
        }
    };
    addSection(tr("Examples for %1").arg(m_boardCombo->currentText()), forBoard);
    addSection(tr("Examples from Custom Libraries"), custom);
    addSection(tr("Other Examples"), other);
    if (m_examplesMenu->isEmpty())
        addDisabled(m_examplesMenu, tr("No examples for this board"));
}

void MainWindow::populateBoardMenu()
{
    clearMenu(m_boardMenu);
    m_boardMenu->addAction(tr("Search Boards..."), this, [this] {
        m_boardCombo->setFocus();
        m_boardCombo->showPopup();
    });
    m_boardMenu->addSeparator();
    if (m_boardCombo->count() <= 1 && m_boardsProcess) {
        addDisabled(m_boardMenu, tr("Loading boards..."));
        return;
    }

    // One submenu per core, e.g. "Arduino AVR Boards", "esp32".
    QMap<QString, QVector<int>> byPlatform;
    for (int i = 0; i < m_boardCombo->count(); ++i)
        byPlatform[m_boardCombo->itemData(i, FqbnRole).toString().section(QLatin1Char(':'), 0, 1)].append(i);
    QStringList platforms = byPlatform.keys();
    std::sort(platforms.begin(), platforms.end(), [this](const QString &a, const QString &b) {
        return m_platformNames.value(a, a).compare(m_platformNames.value(b, b), Qt::CaseInsensitive) < 0;
    });

    auto *group = new QActionGroup(m_boardMenu);
    const QString current = currentFqbn();
    for (const QString &platform : platforms) {
        QMenu *sub = m_boardMenu->addMenu(m_platformNames.value(platform, platform));
        for (int i : byPlatform.value(platform)) {
            const QString fqbn = m_boardCombo->itemData(i, FqbnRole).toString();
            const QString name = m_boardCombo->itemText(i);
            QAction *a = sub->addAction(name);
            a->setCheckable(true);
            a->setChecked(fqbn == current);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [this, fqbn, name] { selectBoard(fqbn, name); });
            if (fqbn == current)
                sub->setTitle(sub->title() + QStringLiteral("  ") + QChar(0x2022));   // marks the core in use
        }
    }
}

void MainWindow::populatePortMenu()
{
    clearMenu(m_portMenu);
    if (m_portsProcess)
        addDisabled(m_portMenu, tr("Scanning ports..."));
    auto *group = new QActionGroup(m_portMenu);
    for (int i = 0; i < m_portCombo->count(); ++i) {
        QAction *a = m_portMenu->addAction(m_portCombo->itemText(i));
        a->setCheckable(true);
        a->setChecked(i == m_portCombo->currentIndex());
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this, i] {
            m_portCombo->setCurrentIndex(i);
            onPortActivated(i);
        });
    }
    if (m_portCombo->count() == 0 && !m_portsProcess)
        addDisabled(m_portMenu, tr("No ports found"));
}

// ---------------------------------------------------------------------------
// Edit commands
// ---------------------------------------------------------------------------

// Acts on the focused text widget (serial input, output pane) or the editor.
void MainWindow::editCommand(int op)
{
    QWidget *focused = QApplication::focusWidget();
    if (auto *line = qobject_cast<QLineEdit *>(focused)) {
        switch (op) {
        case Undo: line->undo(); break;
        case Redo: line->redo(); break;
        case Cut: line->cut(); break;
        case Copy: line->copy(); break;
        case Paste: line->paste(); break;
        case SelectAll: line->selectAll(); break;
        }
        return;
    }
    if (auto *text = qobject_cast<QPlainTextEdit *>(focused)) {
        switch (op) {
        case Undo: text->undo(); break;
        case Redo: text->redo(); break;
        case Cut: text->cut(); break;
        case Copy: text->copy(); break;
        case Paste: text->paste(); break;
        case SelectAll: text->selectAll(); break;
        }
        return;
    }
    switch (op) {
    case Undo: m_editor->undo(); break;
    case Redo: m_editor->redo(); break;
    case Cut: m_editor->cut(); break;
    case Copy: EditorOps::copy(m_editor); break;     // nothing selected: the whole line
    case Paste: EditorOps::paste(m_editor); break;   // a line copy goes above the caret's line
    case SelectAll: m_editor->selectAll(); break;
    }
}

// Ctrl+D (VS Code): select the word, then add its next occurrences as extra selections.
void MainWindow::addNextOccurrence()
{
    QWidget *focused = QApplication::focusWidget();
    if (m_editor && (focused == m_editor || m_editor->isAncestorOf(focused)))
        EditorOps::addNextOccurrence(m_editor);
}

// "// " at the lines' common indentation; removed again if every non-blank line has it.
void MainWindow::toggleComment()
{
    int lineFrom, indexFrom, lineTo, indexTo;
    if (m_editor->hasSelectedText()) {
        m_editor->getSelection(&lineFrom, &indexFrom, &lineTo, &indexTo);
        if (indexTo == 0 && lineTo > lineFrom)
            --lineTo;   // selection ends at the start of the next line
    } else {
        m_editor->getCursorPosition(&lineFrom, &indexFrom);
        lineTo = lineFrom;
    }

    bool allCommented = true;
    int minIndent = INT_MAX;
    for (int l = lineFrom; l <= lineTo; ++l) {
        const QString text = m_editor->text(l);
        const QString trimmed = text.trimmed();
        if (trimmed.isEmpty())
            continue;
        if (!trimmed.startsWith(QLatin1String("//")))
            allCommented = false;
        minIndent = qMin(minIndent, int(text.indexOf(trimmed.at(0))));
    }
    if (minIndent == INT_MAX)
        return;   // only blank lines

    m_editor->beginUndoAction();
    for (int l = lineFrom; l <= lineTo; ++l) {
        const QString text = m_editor->text(l);
        if (text.trimmed().isEmpty())
            continue;
        if (allCommented) {
            const int pos = text.indexOf(QLatin1String("//"));
            const int len = (text.size() > pos + 2 && text.at(pos + 2) == QLatin1Char(' ')) ? 3 : 2;
            m_editor->setSelection(l, pos, l, pos + len);
            m_editor->removeSelectedText();
        } else {
            m_editor->insertAt(QStringLiteral("// "), l, minIndent);
        }
    }
    m_editor->endUndoAction();
    if (lineTo > lineFrom)
        m_editor->setSelection(lineFrom, 0, lineTo, m_editor->text(lineTo).size());
}

void MainWindow::find()
{
    showFindBar(false);
}

void MainWindow::replace()
{
    showFindBar(true);
}

// The box is created on first use (startup rule) and floats at the top right of the editor
// area, under the tabs.
void MainWindow::showFindBar(bool withReplace)
{
    if (!m_findBar) {
        m_findBar = new FindBar(m_tabs->parentWidget());
        m_findBar->setTheme(m_theme);
        m_findBar->setAnchor(m_tabs->tabBar());
    }
    m_findBar->setEditor(m_editor);
    m_findBar->open(withReplace);
}

// Find Next / Find Previous (F3 / Shift+F3): work with the bar closed too, once something was searched.
void MainWindow::findNext(bool forward)
{
    if (!m_findBar || m_findBar->findText().isEmpty()) {
        showFindBar(false);
        return;
    }
    m_findBar->setEditor(m_editor);
    if (!m_findBar->findNext(forward))
        statusBar()->showMessage(tr("\"%1\" not found").arg(m_findBar->findText()), 3000);
}

void MainWindow::goToLine()
{
    int line, index;
    m_editor->getCursorPosition(&line, &index);
    bool ok = false;
    const int target = QInputDialog::getInt(this, tr("Go to Line"), tr("Line (1-%1):").arg(m_editor->lines()),
                                            line + 1, 1, m_editor->lines(), 1, &ok);
    if (!ok)
        return;
    m_editor->setCursorPosition(target - 1, 0);
    m_editor->ensureLineVisible(target - 1);
    m_editor->setFocus();
}

// Go to Definition (F12): jumps to where the name under the caret is declared, in any tab of
// the sketch. The search reads the tabs' text (SymbolFinder); nothing runs until F12 is pressed.
void MainWindow::goToDefinition()
{
    if (!m_editor)
        return;
    const QList<QsciScintilla *> tabs = editors();
    QStringList texts;
    for (const QsciScintilla *editor : tabs)
        texts.append(editor->text());
    const int file = tabs.indexOf(m_editor);
    if (file < 0)
        return;

    // Editor positions are line + character index; the search works with offsets in the text.
    // A character outside the Basic Multilingual Plane is one index but two QString units.
    auto lineStart = [](const QString &text, int line) {
        int start = 0;
        for (int i = 0; i < line; ++i) {
            const int newline = text.indexOf(QLatin1Char('\n'), start);
            if (newline < 0)
                return text.size();
            start = newline + 1;
        }
        return start;
    };
    int line, index;
    m_editor->getCursorPosition(&line, &index);
    const QString &text = texts.at(file);
    int caret = lineStart(text, line);
    for (int i = 0; i < index && caret < text.size(); ++i)
        caret += text.at(caret).isHighSurrogate() ? 2 : 1;

    int wordStart = 0;
    const QString name = SymbolFinder::identifierAt(text, caret, &wordStart);
    if (name.isEmpty()) {
        statusBar()->showMessage(tr("Put the cursor on a name first, then press F12"), 4000);
        return;
    }
    if (SymbolFinder::isKeyword(name)) {
        statusBar()->showMessage(tr("\"%1\" is a C++ keyword").arg(name), 4000);
        return;
    }
    const SymbolFinder::Result found = SymbolFinder::findDefinition(texts, file, wordStart, name);
    if (found.file < 0) {
        statusBar()->showMessage(tr("\"%1\" is not defined in this sketch (it may come from a library or the Arduino core)")
                                     .arg(name), 5000);
        return;
    }
    if (found.file == file && found.pos == wordStart) {
        statusBar()->showMessage(tr("This is where \"%1\" is defined").arg(name), 4000);
        return;
    }

    QsciScintilla *target = tabs.at(found.file);
    const QString &targetText = texts.at(found.file);
    const int targetLine = targetText.left(found.pos).count(QLatin1Char('\n'));
    const int start = lineStart(targetText, targetLine);
    const int indexFrom = targetText.mid(start, found.pos - start).toUcs4().size();
    m_tabs->setCurrentWidget(target);   // makes it m_editor
    target->setSelection(targetLine, indexFrom, targetLine, indexFrom + name.toUcs4().size());
    // Not already on screen: show it a third of the way down instead of on the last line.
    const int first = int(target->SendScintilla(QsciScintilla::SCI_GETFIRSTVISIBLELINE));
    const int onScreen = int(target->SendScintilla(QsciScintilla::SCI_LINESONSCREEN));
    if (targetLine < first || targetLine >= first + onScreen - 1)
        target->SendScintilla(QsciScintilla::SCI_SETFIRSTVISIBLELINE, qMax(0, targetLine - onScreen / 3));
    target->ensureCursorVisible();
    target->setFocus();
    if (found.file != file)
        statusBar()->showMessage(tr("\"%1\" is defined in the tab %2").arg(name, m_tabs->tabText(found.file).trimmed()), 4000);
}

void MainWindow::showSketchFolder()
{
    QDir().mkpath(m_sketchDir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_sketchDir));
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, tr("About REARMduino"),
        tr("<h3>REARMduino %1</h3>"
           "<p>A fast, lightweight Arduino IDE.</p>"
           "<p>Qt %2 &middot; QScintilla %3<br>arduino-cli: %4</p>"
           "<p>Editor font: JetBrains Mono (SIL Open Font License 1.1)</p>")
            .arg(QStringLiteral(MYIDE_VERSION), QString::fromLatin1(qVersion()), QStringLiteral(QSCINTILLA_VERSION_STR),
                 m_cliPath.isEmpty() ? tr("not found yet") : QDir::toNativeSeparators(m_cliPath)));
}

// ---------------------------------------------------------------------------
// Sketch files
// ---------------------------------------------------------------------------

QString MainWindow::sketchbookDir() const
{
    return QSettings().value(QStringLiteral("prefs/sketchbook"), Preferences::defaultSketchbook()).toString();
}

void MainWindow::updateTitle()
{
    QString name = QFileInfo(m_sketchFile).completeBaseName();
    if (m_sketchIsTemp)
        name += tr(" (not saved)");
    setWindowTitle(QStringLiteral("%1[*] | REARMduino").arg(name));
    setWindowModified(anyModified());
}

// Returns false if the user cancelled. Covers all tabs.
bool MainWindow::maybeSave()
{
    if (!anyModified())
        return true;
    const auto answer = QMessageBox::question(
        this, tr("Save changes?"),
        tr("Do you want to save changes to \"%1\"?").arg(QFileInfo(m_sketchFile).completeBaseName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save();
    return answer == QMessageBox::Discard;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_forceClose || maybeSave())
        event->accept();
    else
        event->ignore();
}

#ifdef MYIDE_ACTIVATION
void MainWindow::checkActivation()
{
    Activation::check(this, [this](const Activation::Result &result) {
        // Only a clear "not approved" from the server revokes; no connection or a server
        // problem changes nothing.
        if (result.status == Activation::Status::NotApproved)
            activationRevoked();
    });
}

void MainWindow::activationRevoked()
{
    Activation::clearLicense();   // first, so ending the process during the prompts doesn't keep it
    QMessageBox::warning(this, QStringLiteral("REARMduino"),
                         anyModified() ? tr("This copy of REARMduino is no longer approved on this PC, so it will close. "
                                            "You can save your changes first.")
                                       : tr("This copy of REARMduino is no longer approved on this PC, so it will close."));
    // Save or Discard, no Cancel; asked again if saving didn't happen (e.g. Save As was cancelled).
    while (anyModified()) {
        const auto answer = QMessageBox::question(
            this, tr("Save changes?"),
            tr("Do you want to save changes to \"%1\"?").arg(QFileInfo(m_sketchFile).completeBaseName()),
            QMessageBox::Save | QMessageBox::Discard, QMessageBox::Save);
        if (answer == QMessageBox::Discard || save())
            break;
    }
    m_forceClose = true;
    close();
    QCoreApplication::quit();
}
#endif

void MainWindow::openSketchPath(const QString &path, bool isTemp)
{
    m_sketchIsTemp = isTemp;
    resolveSketch(path);
    if (!isTemp)
        addRecent(m_sketchDir);
    updateTitle();
    m_editor->setFocus();
}

void MainWindow::addRecent(const QString &sketchDir)
{
    QSettings s;
    QStringList recent = s.value(QStringLiteral("recent/sketches")).toStringList();
    recent.removeAll(sketchDir);
    recent.prepend(sketchDir);
    while (recent.size() > kMaxRecent)
        recent.removeLast();
    s.setValue(QStringLiteral("recent/sketches"), recent);
}

// Untitled sketches live in <temp>/myide/sketch_<mmmdd><a-z> until saved.
void MainWindow::newSketch()
{
    if (!maybeSave())
        return;
    const QString base = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("myide"));
    const QString stem = QStringLiteral("sketch_") + QLocale::c().toString(QDate::currentDate(), QStringLiteral("MMMdd")).toLower();
    QString dir;
    for (char c = 'a'; c <= 'z'; ++c) {
        dir = QDir(base).filePath(stem + QLatin1Char(c));
        if (!QFileInfo::exists(dir))
            break;
    }
    openSketchPath(dir, true);
}

void MainWindow::openSketch()
{
    if (!maybeSave())
        return;
    QString file = QFileDialog::getOpenFileName(this, tr("Open Sketch"), sketchbookDir(),
                                                tr("Arduino sketches (*.ino *.pde);;All files (*)"));
    if (file.isEmpty())
        return;

    // arduino-cli needs <name>/<name>.ino; offer to fix it like the Arduino IDE does.
    const QFileInfo fi(file);
    const QString name = fi.completeBaseName();
    if (fi.dir().dirName() != name) {
        const auto answer = QMessageBox::question(
            this, tr("Move into a sketch folder?"),
            tr("\"%1\" must be inside a folder named \"%2\" to compile.\n\nCreate that folder and move the file into it?")
                .arg(fi.fileName(), name));
        if (answer != QMessageBox::Yes)
            return;
        const QString newDir = fi.dir().filePath(name);
        if (QFileInfo::exists(newDir)) {
            QMessageBox::warning(this, tr("Open Sketch"), tr("A folder named \"%1\" already exists there.").arg(name));
            return;
        }
        const QString moved = QDir(newDir).filePath(fi.fileName());
        if (!QDir().mkpath(newDir) || !QFile::rename(file, moved)) {
            QMessageBox::warning(this, tr("Open Sketch"), tr("Could not move the file into \"%1\".").arg(newDir));
            return;
        }
        file = moved;
    }
    openSketchPath(file, false);
}

// Examples are opened as a copy in the temp folder, so the library stays untouched.
void MainWindow::openExample(const QString &exampleDir)
{
    if (!maybeSave())
        return;
    const QString name = QFileInfo(exampleDir).fileName();
    const QString dest = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                             .filePath(QStringLiteral("myide/examples/") + name);
    QDir(dest).removeRecursively();
    if (!copyDir(exampleDir, dest)) {
        appendLog(tr("Error: could not copy example %1").arg(QDir::toNativeSeparators(exampleDir)));
        return;
    }
    openSketchPath(dest, true);
    appendLog(tr("Opened example \"%1\" (a copy; use Save As to keep your changes).").arg(name), Theme::LogKind::Command);
}

bool MainWindow::save()
{
    if (m_sketchIsTemp)
        return saveAs();
    if (!saveSketch())
        return false;
    statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(m_sketchFile)), 3000);
    return true;
}

bool MainWindow::saveAs()
{
    QDir().mkpath(sketchbookDir());
    const QString suggested = QDir(sketchbookDir()).filePath(QFileInfo(m_sketchDir).fileName());
    const QString chosen = QFileDialog::getSaveFileName(this, tr("Save Sketch As"), suggested,
                                                        tr("Sketch folder (*)"), nullptr,
                                                        QFileDialog::DontConfirmOverwrite);
    if (chosen.isEmpty())
        return false;

    const QFileInfo ci(chosen);
    const QString suffix = ci.suffix().toLower();
    const QString name = (suffix == QLatin1String("ino") || suffix == QLatin1String("pde")) ? ci.completeBaseName()
                                                                                          : ci.fileName();
    if (!validSketchName(name)) {
        QMessageBox::warning(this, tr("Save Sketch As"),
                             tr("\"%1\" is not a valid sketch name.\n\nUse letters, digits, _ - and . "
                                "(not starting with - or .), at most 63 characters.").arg(name));
        return false;
    }
    const QString newDir = ci.dir().filePath(name);
    if (QFileInfo::exists(newDir) && QDir(newDir) != QDir(m_sketchDir)) {
        QMessageBox::warning(this, tr("Save Sketch As"), tr("A folder named \"%1\" already exists there.").arg(name));
        return false;
    }
    if (!QDir().mkpath(newDir)) {
        QMessageBox::warning(this, tr("Save Sketch As"), tr("Could not create \"%1\".").arg(newDir));
        return false;
    }

    // Carry the sketch's other files (headers, data, ...) along. Files open in
    // tabs are written from the editors below instead.
    QSet<QString> tabFiles;
    for (const QsciScintilla *editor : editors())
        tabFiles.insert(QFileInfo(editor->property("filePath").toString()).absoluteFilePath());
    const QDir oldDir(m_sketchDir);
    for (const QFileInfo &fi : oldDir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (tabFiles.contains(fi.absoluteFilePath()))
            continue;
        const QString dst = QDir(newDir).filePath(fi.fileName());
        if (fi.isDir())
            copyDir(fi.absoluteFilePath(), dst);
        else
            QFile::copy(fi.absoluteFilePath(), dst);
    }

    // Main tab becomes <name>.ino; the other tabs keep their file names.
    const QString newMain = QDir(newDir).filePath(name + QStringLiteral(".ino"));
    for (QsciScintilla *editor : editors()) {
        const QString old = editor->property("filePath").toString();
        const bool isMain = QFileInfo(old).absoluteFilePath() == QFileInfo(m_sketchFile).absoluteFilePath();
        editor->setProperty("filePath", isMain ? newMain : QDir(newDir).filePath(QFileInfo(old).fileName()));
    }
    m_sketchDir = newDir;
    m_sketchFile = newMain;
    m_sketchIsTemp = false;
    if (m_manual)
        m_manual->setSketchDir(m_sketchDir);   // its JSON file was copied above
    if (m_guide)
        m_guide->setSketchDir(m_sketchDir);
    if (!saveSketch())
        return false;
    for (QsciScintilla *editor : editors())
        updateTabTitle(editor);
    addRecent(m_sketchDir);
    updateTitle();
    statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(m_sketchFile)), 3000);
    return true;
}

// ---------------------------------------------------------------------------
// Preferences / Advanced settings
// ---------------------------------------------------------------------------

void MainWindow::loadPreferences()
{
    const Preferences p = Preferences::load();
    m_editorPointSize = p.fontSize;
    m_tabWidth = p.tabWidth;
    m_verbose = p.verbose;
    m_warnings = p.warnings;
}

void MainWindow::applyEditorPreferences()
{
    for (QsciScintilla *editor : editors()) {
        editor->setTabWidth(m_tabWidth);
        Theme::applyToEditor(editor, static_cast<QsciLexerCPP *>(editor->lexer()), m_theme,
                             Theme::monoFont(m_editorPointSize));
        updateMarginWidth(editor);
    }
}

QStringList MainWindow::compileOptions() const
{
    QStringList options;
    if (m_verbose)
        options << QStringLiteral("-v");
    if (m_warnings != QLatin1String("default"))
        options << QStringLiteral("--warnings") << m_warnings;
    // Portable copy: besides its bundled libraries, the ones this PC's user already has.
    const QString pcLibraries = Portable::pcLibrariesDir();
    if (!pcLibraries.isEmpty())
        options << QStringLiteral("--libraries") << QDir::toNativeSeparators(pcLibraries);
    return options;
}

void MainWindow::showPreferences()
{
    PreferencesDialog dialog(Preferences::load(), this);
    dialog.setStyleSheet(Theme::styleSheet(m_theme));
    if (dialog.exec() != QDialog::Accepted)
        return;
    const Preferences p = dialog.result();
    p.save();
    loadPreferences();
    applyTheme(p.light ? Theme::Mode::Light : Theme::Mode::Dark);
    applyEditorPreferences();
}

void MainWindow::showAdvancedSettings(int tab)
{
    AdvancedSettingsDialog dialog(m_shortcutActions, tab, this);
    dialog.setStyleSheet(Theme::styleSheet(m_theme));
    if (dialog.exec() != QDialog::Accepted)
        return;
    applyShortcuts();
    m_cliPath.clear();   // re-resolve (path may have changed)
}

// ---------------------------------------------------------------------------
// USB drivers and the portable version (Windows)
// ---------------------------------------------------------------------------

void MainWindow::showPortableBuilder()
{
    PortableBuilder dlg(cliPath(), Portable::cliEnvironment(), m_sketchDir, this);
    dlg.exec();
}

// The Serial Monitor could not open the port, or the board stopped taking data:
// after motor/relay noise the board's USB chip can hang and the port stays "busy"
// or silent until the board is unplugged. Restarting the USB device does the same.
void MainWindow::offerUsbRestart(const QString &portName, const QString &error)
{
    if (m_usbRestartBusy || portName.isEmpty())
        return;
    if (!UsbDrivers::canRestartPorts()) {
        appendLog(tr("%1 seems stuck (%2). Close any other program using it; otherwise unplug the board "
                     "and plug it in again.").arg(portName, error), Theme::LogKind::Warning);
        return;
    }
    m_usbRestartBusy = true;
    QMessageBox box(QMessageBox::Question, tr("Port Stuck"),
                    tr("%1 cannot be used: %2").arg(portName, error), QMessageBox::NoButton, this);
    box.setInformativeText(
        tr("If another program (for example the Arduino IDE's Serial Monitor) has %1 open, close it instead.\n\n"
           "Otherwise the board's USB chip is probably stuck, which can happen when it switches a motor or relay. "
           "Restarting its USB device is the same as unplugging the board and plugging it back in.%2")
            .arg(portName, UsbDrivers::supported() ? tr(" Windows will ask for administrator permission.") : QString()));
    QPushButton *restart = box.addButton(tr("Restart USB Device"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(restart);
    box.exec();
    if (box.clickedButton() != restart) {
        m_usbRestartBusy = false;
        return;
    }
    runUsbRestart(portName);
}

// Tools > Restart USB Device: the same restart, any time (e.g. the monitor went
// silent without an error).
void MainWindow::restartUsbDevice()
{
    if (m_usbRestartBusy)
        return;
    const QString portName = currentPort();
    if (portName.isEmpty()) {
        appendLog(tr("Restart USB Device: no port selected."), Theme::LogKind::Warning);
        return;
    }
    if (!isPortPresent(portName)) {
        appendLog(tr("Restart USB Device: %1 is disconnected.").arg(portName), Theme::LogKind::Warning);
        return;
    }
    m_usbRestartBusy = true;
    const QString info = tr("This is the same as unplugging the board and plugging it back in; "
                            "the running sketch restarts.%1")
                             .arg(UsbDrivers::supported() ? tr(" Windows will ask for administrator permission.")
                                                          : QString());
    if (QMessageBox::question(this, tr("Restart USB Device"),
                              tr("Restart the USB device of %1?").arg(portName) + QStringLiteral("\n\n") + info,
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes)
        != QMessageBox::Yes) {
        m_usbRestartBusy = false;
        return;
    }
    runUsbRestart(portName);
}

void MainWindow::runUsbRestart(const QString &portName)
{
    if (m_serial)
        m_serial->closePort();
    appendLog(tr("Restarting the USB device of %1...").arg(portName), Theme::LogKind::Command);
    UsbDrivers::restartPort(portName, this, [this, portName](bool ok, const QString &message) {
        m_usbRestartBusy = false;
        appendLog(message, ok ? Theme::LogKind::Success : Theme::LogKind::Error);
        if (!ok)
            return;
        // Back on the same port name after re-enumeration: reopen (the board resets).
        if (m_serial && m_serial->isVisible() && m_serial->portName() == portName)
            m_serial->reopenWithRetry(10);
        // Not back under the same name: the board re-enumerated as another port or
        // not at all. Report it, since that points at a hardware/electrical problem.
        QTimer::singleShot(5000, this, [this, portName] {
            if (!isPortPresent(portName))
                appendLog(tr("%1 did not come back after the USB restart. If the board now shows under another "
                             "port, or not at all, check its power and wiring.").arg(portName),
                          Theme::LogKind::Warning);
        });
    });
}

void MainWindow::checkUsbDrivers(bool interactive)
{
    const QList<UsbDrivers::Device> boards = UsbDrivers::boards();
    QList<UsbDrivers::Kind> missing;
    QStringList missingNames;
    for (const UsbDrivers::Device &d : boards) {
        if (d.hasDriver || missing.contains(d.kind))
            continue;
        if (!interactive && m_driverPromptsShown.contains(int(d.kind)))
            continue;   // asked already this session
        missing.append(d.kind);
        missingNames.append(QStringLiteral("%1 (%2)").arg(d.name, d.hardwareId));
    }

    if (missing.isEmpty()) {
        if (!interactive)
            return;
        QStringList lines;
        for (const UsbDrivers::Device &d : boards)
            lines << QStringLiteral("- %1 (%2): %3").arg(d.name, d.hardwareId, d.hasDriver ? tr("driver OK") : tr("no driver"));
        const QString ch340 = UsbDrivers::installedCh340Version();
        QMessageBox::information(this, tr("USB Drivers"),
            (lines.isEmpty() ? tr("No Arduino or CH340 board is plugged in.") : tr("Plugged-in boards:\n%1").arg(lines.join(QLatin1Char('\n'))))
            + QStringLiteral("\n\n")
            + (ch340.isEmpty() ? tr("CH340 driver (clone boards): not installed.")
                               : tr("CH340 driver (clone boards): installed, version %1.").arg(ch340))
            + QStringLiteral("\n")
            + tr("Bundled drivers: Arduino %1, CH340 %2.")
                  .arg(UsbDrivers::bundledDir(UsbDrivers::Kind::Arduino).isEmpty() ? tr("no") : tr("yes"),
                       UsbDrivers::bundledDir(UsbDrivers::Kind::Ch340).isEmpty() ? tr("no") : tr("yes")));
        return;
    }

    for (UsbDrivers::Kind kind : missing) {
        m_driverPromptsShown.insert(int(kind));
        const QString name = UsbDrivers::kindName(kind);
        appendLog(tr("USB: a %1 board is plugged in but has no driver: %2").arg(name, missingNames.join(QStringLiteral(", "))),
                  Theme::LogKind::Warning);
        if (UsbDrivers::bundledDir(kind).isEmpty()) {
            const QString hint = kind == UsbDrivers::Kind::Ch340
                ? tr("Install the CH340 driver from the chip maker (wch.cn, CH341SER.EXE), then plug the board in again.")
                : tr("Install the Arduino IDE (it installs the drivers), or connect to the internet so Windows Update can find one.");
            appendLog(hint, Theme::LogKind::Warning);
            if (interactive)
                QMessageBox::information(this, tr("USB Drivers"), tr("The %1 board has no driver, and none is bundled with this copy.\n\n%2").arg(name, hint));
            continue;
        }
        const auto answer = QMessageBox::question(this, tr("Install USB Driver"),
            tr("A %1 board is plugged in but Windows has no driver for it:\n%2\n\n"
               "Install the bundled %1 driver now? Windows will ask for administrator permission.")
                .arg(name, missingNames.join(QLatin1Char('\n'))));
        if (answer != QMessageBox::Yes)
            continue;
        appendLog(tr("USB: installing the %1 driver...").arg(name), Theme::LogKind::Command);
        UsbDrivers::install(kind, this, [this](bool ok, const QString &message) {
            appendLog(QStringLiteral("USB: ") + message, ok ? Theme::LogKind::Success : Theme::LogKind::Error);
            m_bottomTabs->setCurrentIndex(0);
            if (ok)
                scanPorts();
        });
    }
}
