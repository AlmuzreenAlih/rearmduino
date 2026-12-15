#include "EditorOps.h"

#include <Qsci/qsciscintilla.h>

#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QPoint>
#include <QSet>
#include <QString>

#include <algorithm>

namespace {

using Sci = QsciScintillaBase;

// Clipboard marker of a line copy (Ctrl+C with nothing selected).
const char kLineMime[] = "application/x-rearmduino-line";

int selectionCount(QsciScintilla *e)
{
    return int(e->SendScintilla(Sci::SCI_GETSELECTIONS));
}

bool allSelectionsEmpty(QsciScintilla *e)
{
    for (int i = 0, n = selectionCount(e); i < n; ++i) {
        if (e->SendScintilla(Sci::SCI_GETSELECTIONNSTART, i) != e->SendScintilla(Sci::SCI_GETSELECTIONNEND, i))
            return false;
    }
    return true;
}

QString eolString(QsciScintilla *e)
{
    switch (e->eolMode()) {
    case QsciScintilla::EolWindows: return QStringLiteral("\r\n");
    case QsciScintilla::EolMac: return QStringLiteral("\r");
    default: return QStringLiteral("\n");
    }
}

bool isContinuationByte(char c)
{
    return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
}

} // namespace

namespace EditorOps {

void enableMultiCursor(QsciScintilla *editor)
{
    editor->SendScintilla(Sci::SCI_SETMULTIPLESELECTION, 1);
    editor->SendScintilla(Sci::SCI_SETADDITIONALSELECTIONTYPING, 1);
    editor->SendScintilla(Sci::SCI_SETMULTIPASTE, 1);   // SC_MULTIPASTE_EACH: paste into every selection
}

void addNextOccurrence(QsciScintilla *e)
{
    const int main = int(e->SendScintilla(Sci::SCI_GETMAINSELECTION));
    const long caret = e->SendScintilla(Sci::SCI_GETSELECTIONNCARET, main);
    const long anchor = e->SendScintilla(Sci::SCI_GETSELECTIONNANCHOR, main);

    if (selectionCount(e) == 1 && caret == anchor) {
        // First press: select the word at the caret, and remember it was a whole word.
        const long start = e->SendScintilla(Sci::SCI_WORDSTARTPOSITION, caret, 1);
        const long end = e->SendScintilla(Sci::SCI_WORDENDPOSITION, caret, 1);
        if (start == end)
            return;
        e->SendScintilla(Sci::SCI_SETSELECTION, end, start);   // caret, anchor
        e->setProperty("addNextWord", QPoint(int(start), int(end)));
        e->setProperty("addNextWholeWord", true);
        return;
    }
    if (selectionCount(e) == 1) {
        // A single selection: whole words only if it is still the word picked by the first press.
        const QPoint word = e->property("addNextWord").toPoint();
        const bool sameWord = !e->property("addNextWord").isNull()
                              && word == QPoint(int(qMin(caret, anchor)), int(qMax(caret, anchor)));
        e->setProperty("addNextWholeWord", sameWord);
    }
    const bool wholeWord = e->property("addNextWholeWord").toBool();
    e->SendScintilla(Sci::SCI_SETSEARCHFLAGS, Sci::SCFIND_MATCHCASE | (wholeWord ? Sci::SCFIND_WHOLEWORD : 0));
    e->SendScintilla(Sci::SCI_TARGETWHOLEDOCUMENT);   // the search runs inside the target
    e->SendScintilla(Sci::SCI_MULTIPLESELECTADDNEXT);
    const int added = int(e->SendScintilla(Sci::SCI_GETMAINSELECTION));
    e->SendScintilla(Sci::SCI_SCROLLRANGE, e->SendScintilla(Sci::SCI_GETSELECTIONNANCHOR, added),
                     e->SendScintilla(Sci::SCI_GETSELECTIONNCARET, added));
}

void copy(QsciScintilla *e)
{
    if (!allSelectionsEmpty(e)) {
        e->copy();
        return;
    }
    // The line of every caret, each once, top to bottom.
    QSet<int> seen;
    QList<int> lines;
    for (int i = 0, n = selectionCount(e); i < n; ++i) {
        const int line = int(e->SendScintilla(Sci::SCI_LINEFROMPOSITION, e->SendScintilla(Sci::SCI_GETSELECTIONNCARET, i)));
        if (!seen.contains(line)) {
            seen.insert(line);
            lines.append(line);
        }
    }
    std::sort(lines.begin(), lines.end());
    QString text;
    for (int line : lines) {
        QString lineText = e->text(line);   // with its line ending, if it has one
        if (!lineText.endsWith(QLatin1Char('\n')) && !lineText.endsWith(QLatin1Char('\r')))
            lineText += eolString(e);       // the last line of the file
        text += lineText;
    }
    auto *mime = new QMimeData;
    mime->setText(text);
    mime->setData(QLatin1String(kLineMime), QByteArray("1"));
    QApplication::clipboard()->setMimeData(mime);
}

void paste(QsciScintilla *e)
{
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    if (e->isReadOnly() || !mime || !mime->hasFormat(QLatin1String(kLineMime)) || selectionCount(e) != 1
        || !allSelectionsEmpty(e)) {
        e->paste();
        return;
    }
    const QString text = mime->text();
    int line, index;
    e->getCursorPosition(&line, &index);
    int added = text.count(QLatin1Char('\n'));
    if (added == 0)
        added = text.count(QLatin1Char('\r'));
    e->beginUndoAction();
    e->insertAt(text, line, 0);
    e->endUndoAction();
    e->setCursorPosition(line + added, index);
}

void replaceAllText(QsciScintilla *e, const QString &text)
{
    const QByteArray oldBytes = e->text().toUtf8();
    const QByteArray newBytes = text.toUtf8();
    if (oldBytes == newBytes)
        return;
    // Common start and end, never splitting a UTF-8 character.
    const int maxCommon = qMin(oldBytes.size(), newBytes.size());
    int prefix = 0;
    while (prefix < maxCommon && oldBytes.at(prefix) == newBytes.at(prefix))
        ++prefix;
    while (prefix > 0 && ((prefix < oldBytes.size() && isContinuationByte(oldBytes.at(prefix)))
                          || (prefix < newBytes.size() && isContinuationByte(newBytes.at(prefix)))))
        --prefix;
    int suffix = 0;
    while (suffix < maxCommon - prefix
           && oldBytes.at(oldBytes.size() - 1 - suffix) == newBytes.at(newBytes.size() - 1 - suffix))
        ++suffix;
    while (suffix > 0 && isContinuationByte(oldBytes.at(oldBytes.size() - suffix)))
        --suffix;

    const QByteArray middle = newBytes.mid(prefix, newBytes.size() - prefix - suffix);
    // A caret inside the replaced part would jump to its start: keep its line and column instead.
    const long caretPos = e->SendScintilla(Sci::SCI_GETCURRENTPOS);
    const bool caretInside = selectionCount(e) == 1 && caretPos > prefix && caretPos < oldBytes.size() - suffix;
    int caretLine, caretIndex;
    e->getCursorPosition(&caretLine, &caretIndex);
    const long firstVisible = e->SendScintilla(Sci::SCI_GETFIRSTVISIBLELINE);
    e->beginUndoAction();
    e->SendScintilla(Sci::SCI_SETTARGETSTART, prefix);
    e->SendScintilla(Sci::SCI_SETTARGETEND, oldBytes.size() - suffix);
    // The (unsigned long, void *) overload exists in every QScintilla version (the Pi has 2.11).
    e->SendScintilla(Sci::SCI_REPLACETARGET, static_cast<unsigned long>(middle.size()),
                     static_cast<void *>(const_cast<char *>(middle.constData())));
    e->endUndoAction();
    if (caretInside) {
        e->setCursorPosition(qMin(caretLine, e->lines() - 1), caretIndex);   // the column is clamped to the line
        e->SendScintilla(Sci::SCI_SETFIRSTVISIBLELINE, firstVisible);
    }
}

} // namespace EditorOps
