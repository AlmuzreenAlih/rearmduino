#pragma once

class QsciScintilla;
class QString;

// VS Code-style editing commands on a QScintilla editor.
namespace EditorOps {

// Multiple selections: typing and pasting go to every selection (Ctrl+D needs this).
void enableMultiCursor(QsciScintilla *editor);

// Ctrl+D. No selection: selects the word at the caret. With a selection: adds the next
// occurrence of the selected text as another selection (wrapping around), so typing edits
// all of them at once. Case-sensitive; whole words only when it started from the caret's word.
void addNextOccurrence(QsciScintilla *editor);

// Ctrl+C. Nothing selected: copies the caret's whole line (marked as a "line" copy).
void copy(QsciScintilla *editor);

// Ctrl+V. A "line" copy and nothing selected: inserts it above the caret's line (so copy +
// paste duplicates a line); the caret stays where it was in its line. Otherwise a normal paste.
void paste(QsciScintilla *editor);

// Puts `text` (a file's new contents) into the editor, changing only the part that differs,
// so the caret, the selection and the scroll position stay where they were. One undo step.
void replaceAllText(QsciScintilla *editor, const QString &text);

} // namespace EditorOps
