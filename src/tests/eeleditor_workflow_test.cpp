#include <cstdio>
#include <cstdlib>
#define CHECK(c) do {if(!(c)){fprintf(stderr,"check failed %s:%d: %s\n",__FILE__,__LINE__,#c);exit(1);}} while(0)

#include <QApplication>
#include <QFileDialog>
#include <QFile>
#include <QListWidget>
#include <QLineEdit>
#include <QMessageBox>
#include <QSignalSpy>
#include <QCryptographicHash>
#include <QTest>
#include "model/executiondiagnostic.h"
#include "model/eelhighlighter.h"
#include <QTemporaryDir>
#include <QTimer>

#include "eeleditor.h"
#include "model/codecontainer.h"
#include "widgets/codeeditor.h"
#include "widgets/projectview.h"

static void writeScript(const QString& path, const QByteArray& source)
{
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Text));
    CHECK(file.write(source) == source.size());
}

static QByteArray readBytes(const QString &path)
{
    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

static void editDocument(CodeEditor *editor, const QString &source)
{
    editor->selectAll();
    editor->insertPlainText(source);
    CHECK(editor->document()->isModified());
}

static void dismissSaveErrorDialog(const QString &expectedPath)
{
    auto *timer = new QTimer(qApp);
    timer->setInterval(1);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, expectedPath] {
        for (QWidget *widget : QApplication::topLevelWidgets())
        {
            auto *message = qobject_cast<QMessageBox *>(widget);
            if (message && message->isVisible())
            {
                CHECK(message->text().contains(expectedPath));
                message->accept();
                timer->stop();
                timer->deleteLater();
                return;
            }
        }
    });
    timer->start();
}

static EditorSubmission submission(quint64 id,const QString &path,const QByteArray &bytes) {
 return {id,path,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256),bytes};
}
static EditorCompletion failure(const EditorSubmission &s,int line) {
 EditorCompletion c;c.requestId=s.requestId;c.path=s.path;c.sourceSha256=s.sourceSha256;c.submittedSource=s.submittedSource;
 c.terminal=EditorCompletion::Failed;c.sourceLine=line;c.sectionLine=1;c.section="sample";c.loadResult=-3;c.message="987: misleading display prefix";return c;
}
static void ownedDiagnostics(const QString &path,const QString &other) {
 const QByteArray raw="@sample\r\nspl0=;\r\n@block\r\nb=1;\r\n@slider\r\ng=1;\r\n@init\r\nx=1; // UTF8: \xc3\xa9\r\n";
 writeScript(path,raw);writeScript(other,"@sample\nspl0=spl0;\n");
 CodeContainer loaded(path);CHECK(loaded.codeLoaded);const QString original=loaded.code;
 writeScript(path,QByteArray("\xc0\xaf"));CHECK(!loaded.reloadCode());
 CHECK(loaded.codeLoaded && loaded.code==original && loaded.path==path);writeScript(path,raw);

 EELEditor editor;editor.openNewScript(path);editor.show();QCoreApplication::processEvents();
 auto *code=editor.findChild<CodeEditor*>();auto *projects=editor.findChild<ProjectView*>();auto *hl=editor.findChild<EELHighlighter*>();CHECK(code && projects && hl);
 quint64 id=1;
 for(int line:{2,4,6,8}){
  auto source=submission(id++,path,raw);editor.onExecutionSubmitted(source);
  CHECK(QFile::remove(path));editor.onExecutionCompleted(failure(source,line));CHECK(hl->getErrorLine()==line-1);
  QTest::qWait(450);CHECK(hl->getErrorLine()==line-1);writeScript(path,raw);
 }
 for(int line:{0,999}){auto source=submission(id++,path,raw);editor.onExecutionSubmitted(source);editor.onExecutionCompleted(failure(source,line));CHECK(hl->getErrorLine()==-1);}
 // Marker diagnostics use the owned global source line, independent of display text.
 for(const QString &section:{QString("duplicate"),QString("unsupported")}){auto source=submission(id++,path,raw);editor.onExecutionSubmitted(source);auto c=failure(source,3);c.section=section;c.loadResult=-6;editor.onExecutionCompleted(c);CHECK(hl->getErrorLine()==2);}
 auto source=submission(id++,path,raw);editor.onExecutionSubmitted(source);auto c=failure(source,2);c.terminal=EditorCompletion::Superseded;editor.onExecutionCompleted(c);CHECK(hl->getErrorLine()==-1);
 source=submission(id++,path,raw);editor.onExecutionSubmitted(source);c=failure(source,2);c.terminal=EditorCompletion::Closed;editor.onExecutionCompleted(c);CHECK(hl->getErrorLine()==-1);
 // Editing, including undo to identical bytes, invalidates the accepted document generation.
 source=submission(id++,path,raw);editor.onExecutionSubmitted(source);code->moveCursor(QTextCursor::End);code->insertPlainText(" ");code->undo();editor.onExecutionCompleted(failure(source,2));CHECK(hl->getErrorLine()==-1);
 source=submission(id++,path,raw);editor.onExecutionSubmitted(source);editor.openNewScript(other);projects->setCurrentRow(0);QCoreApplication::processEvents();editor.onExecutionCompleted(failure(source,2));CHECK(hl->getErrorLine()==-1);
 source=submission(id++,path,raw);editor.onExecutionSubmitted(source);projects->closeCurrentFile();editor.openNewScript(path);editor.onExecutionCompleted(failure(source,2));CHECK(hl->getErrorLine()==-1);
 // A newer same-path request owns the marker; older success cannot clear it.
 source=submission(id++,path,raw);editor.onExecutionSubmitted(source);auto newer=submission(id++,path,raw);editor.onExecutionSubmitted(newer);editor.onExecutionCompleted(failure(newer,4));CHECK(hl->getErrorLine()==3);
 c=failure(source,2);c.terminal=EditorCompletion::Published;editor.onExecutionCompleted(c);CHECK(hl->getErrorLine()==3);
 c=failure(newer,2);c.sourceSha256=QByteArray(32,'x');editor.onExecutionCompleted(c);CHECK(hl->getErrorLine()==3);
 code=editor.findChild<CodeEditor*>();code->moveCursor(QTextCursor::End);code->insertPlainText(" ");CHECK(hl->getErrorLine()==-1);
 // Invalid disk input never replaces a loaded document or creates a runnable blank one.
 int count=projects->count();const QString current=projects->getCurrentFile()->path;const QString text=code->toPlainText();
 for(const QByteArray &bad:{QByteArray("\xc0\xaf"),QByteArray("\xed\xa0\x80"),QByteArray("\xe2\x82"),QByteArray("@sample\nspl0=1;\0x",18)}){
  writeScript(other,bad);editor.openNewScript(other);CHECK(projects->count()==count);CHECK(projects->getCurrentFile()->path==current);CHECK(code->toPlainText()==text);CHECK(readBytes(other)==bad);
 }
 editor.openNewScript(other+".missing");CHECK(projects->count()==count);CHECK(projects->getCurrentFile()->path==current);
}
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    if(app.arguments().contains("--intentional-failure"))CHECK(false);
    QTemporaryDir temporary;
    CHECK(temporary.isValid());

    const QString firstPath = temporary.filePath("first.eel");
    const QString secondPath = temporary.filePath("second.eel");
    writeScript(firstPath, "@init\nfirst = 1;\n@sample\nspl0 = spl0;\n");
    writeScript(secondPath, "@init\nsecond = 2;\n@sample\nspl1 = spl1;\n");

    EELEditor editor;
    QSignalSpy executions(&editor, &EELEditor::executionRequested);
    QSignalSpy saves(&editor, &EELEditor::scriptSaved);
    editor.openNewScript(firstPath);

    auto* codeEditor = editor.findChild<CodeEditor*>();
    auto* projectView = editor.findChild<ProjectView*>();
    CHECK(codeEditor != nullptr);
    CHECK(projectView != nullptr);
    CHECK(projectView->count() == 1);

    editDocument(codeEditor, "@init\nfirst = 7;\n@sample\nspl0 = spl0;\n");
    editor.runCode();
    CHECK(executions.count() == 1);
    CHECK(executions.at(0).at(0).toString() == firstPath);
    QFile first(firstPath);
    CHECK(first.open(QIODevice::ReadOnly));
    CHECK(first.readAll().contains("first = 7;"));
    CHECK(!codeEditor->document()->isModified());

    const QString saveAsPath = temporary.filePath("saved-as.eel");
    editDocument(codeEditor, "@init\nfirst = 8;\n@sample\nspl0 = spl0;\n");
    QTimer::singleShot(0, [saveAsPath] {
        for (QWidget* widget : QApplication::topLevelWidgets())
        {
            auto* dialog = qobject_cast<QFileDialog*>(widget);
            if (dialog && dialog->isVisible())
            {
                dialog->selectFile(saveAsPath);
                CHECK(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection));
                return;
            }
        }
    });
    const auto beforeSaveAs=submission(10000,firstPath,codeEditor->toPlainText().toUtf8());
    editor.onExecutionSubmitted(beforeSaveAs);
    editor.saveProjectAs();
    editor.onExecutionCompleted(failure(beforeSaveAs,2));
    CHECK(editor.findChild<EELHighlighter*>()->getErrorLine()==-1);
    /* The static file-dialog helper may normalize the temporary path; inspect
     * the editor's adopted container path as the authority. */
    const QString adoptedPath = projectView->getCurrentFile()->path;
    CHECK(adoptedPath == saveAsPath);
    CHECK(projectView->currentItem()->toolTip() == saveAsPath);
    QFile originalAfterSaveAs(firstPath);
    CHECK(originalAfterSaveAs.open(QIODevice::ReadOnly));
    CHECK(originalAfterSaveAs.readAll().contains("first = 7;"));
    QFile adopted(adoptedPath);
    CHECK(adopted.open(QIODevice::ReadOnly));
    CHECK(adopted.readAll().contains("first = 8;"));
    CHECK(saves.count() == 1);
    CHECK(!codeEditor->document()->isModified());
    editDocument(codeEditor, "@init\nfirst = 10;\n@sample\nspl0 = spl0;\n");
    editor.saveProject();
    QFile savedAgain(adoptedPath);
    CHECK(savedAgain.open(QIODevice::ReadOnly));
    CHECK(savedAgain.readAll().contains("first = 10;"));
    CHECK(saves.count() == 2);
    CHECK(!codeEditor->document()->isModified());

    const QString pathBeforeCancelledSaveAs = projectView->getCurrentFile()->path;
    const int savesBeforeCancelledSaveAs = saves.count();
    editDocument(codeEditor, "@init\nfirst = 10.5;\n@sample\nspl0 = spl0;\n");
    QTimer::singleShot(0, [] {
        for (QWidget *widget : QApplication::topLevelWidgets())
        {
            auto *dialog = qobject_cast<QFileDialog *>(widget);
            if (dialog && dialog->isVisible())
            {
                CHECK(QMetaObject::invokeMethod(dialog, "reject", Qt::DirectConnection));
                return;
            }
        }
    });
    editor.saveProjectAs();
    CHECK(projectView->getCurrentFile()->path == pathBeforeCancelledSaveAs);
    CHECK(projectView->currentItem()->toolTip() == pathBeforeCancelledSaveAs);
    CHECK(saves.count() == savesBeforeCancelledSaveAs);
    CHECK(codeEditor->document()->isModified());
    CHECK(codeEditor->toPlainText().contains("first = 10.5;"));
    /* Restore the existing fixture's expected dirty edit for subsequent save
     * failure assertions, without committing the cancelled candidate. */
    editDocument(codeEditor, "@init\nfirst = 11;\n@sample\nspl0 = spl0;\n");

    const QByteArray lastSavedBytes = readBytes(adoptedPath);
    const QString failedEdit = "@init\nfirst = 11;\n@sample\nspl0 = spl0;\n";
    editDocument(codeEditor, failedEdit);
    CodeContainerSetSaveCommitFailureForTests(true);
    dismissSaveErrorDialog(adoptedPath);
    editor.saveProject();
    CodeContainerSetSaveCommitFailureForTests(false);
    CHECK(codeEditor->document()->isModified());
    CHECK(projectView->getCurrentFile()->code == failedEdit);
    CHECK(readBytes(adoptedPath) == lastSavedBytes);
    CHECK(saves.count() == 2);

    CodeContainerSetSaveCommitFailureForTests(true);
    dismissSaveErrorDialog(adoptedPath);
    editor.runCode();
    CodeContainerSetSaveCommitFailureForTests(false);
    CHECK(executions.count() == 1);
    CHECK(codeEditor->document()->isModified());
    CHECK(projectView->getCurrentFile()->code == failedEdit);
    CHECK(readBytes(adoptedPath) == lastSavedBytes);

    const QString failedSaveAsPath = temporary.filePath("failed-save-as.eel");
    QTimer::singleShot(0, [failedSaveAsPath] {
        for (QWidget* widget : QApplication::topLevelWidgets())
        {
            auto* dialog = qobject_cast<QFileDialog*>(widget);
            if (dialog && dialog->isVisible())
            {
                dialog->selectFile(failedSaveAsPath);
                CHECK(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection));
                return;
            }
        }
    });
    CodeContainerSetSaveCommitFailureForTests(true);
    dismissSaveErrorDialog(failedSaveAsPath);
    editor.saveProjectAs();
    CodeContainerSetSaveCommitFailureForTests(false);
    CHECK(projectView->getCurrentFile()->path == adoptedPath);
    CHECK(projectView->currentItem()->toolTip() == adoptedPath);
    CHECK(!QFile::exists(failedSaveAsPath));
    CHECK(codeEditor->document()->isModified());
    CHECK(projectView->getCurrentFile()->code == failedEdit);
    CHECK(saves.count() == 2);

    editor.openNewScript(secondPath);
    CHECK(projectView->count() == 2);
    projectView->setCurrentRow(0);
    QCoreApplication::processEvents();
    CHECK(projectView->getCurrentFile()->path == adoptedPath);
    editDocument(codeEditor, "@init\nfirst = 9;\n@sample\nspl0 = spl0;\n");
    projectView->setCurrentRow(1);
    QCoreApplication::processEvents();
    CHECK(projectView->getCurrentFile()->path == secondPath);
    projectView->setCurrentRow(0);
    QCoreApplication::processEvents();
    CHECK(projectView->getCurrentFile()->path == adoptedPath);
    CHECK(codeEditor->toPlainText().contains("first = 9;"));
    projectView->closeCurrentFile();
    CHECK(projectView->count() == 1);
    editor.openNewScript(adoptedPath);
    CHECK(projectView->count() == 2);
    CHECK(projectView->getCurrentFile()->path == adoptedPath);
    CHECK(codeEditor->toPlainText().contains("first = 10;"));

    const QString newDocumentPath = temporary.filePath("new-document.eel");
    QTimer::singleShot(0, [temporaryPath = temporary.path()] {
        for (QWidget *widget : QApplication::topLevelWidgets())
        {
            if (widget->windowTitle() != QStringLiteral("Create new script"))
                continue;
            auto *directory = widget->findChild<QLineEdit *>("directory");
            auto *filename = widget->findChild<QLineEdit *>("filename");
            CHECK(directory && filename);
            directory->setText(temporaryPath);
            filename->setText(QStringLiteral("new-document"));
            CHECK(QMetaObject::invokeMethod(widget, "accept", Qt::DirectConnection));
            return;
        }
    });
    editor.newProject();
    CHECK(projectView->count() == 3);
    CHECK(projectView->getCurrentFile()->path == newDocumentPath);
    editDocument(codeEditor, "@init\nnewValue = 42;\n@sample\nspl0 = spl0;\n");
    editor.runCode();
    CHECK(executions.count() == 2);
    CHECK(executions.constLast().at(0).toString() == newDocumentPath);
    CHECK(!codeEditor->document()->isModified());
    CHECK(readBytes(newDocumentPath).contains("newValue = 42;"));

    ownedDiagnostics(temporary.filePath("diagnostic.eel"),temporary.filePath("other.eel"));
    return 0;
}
