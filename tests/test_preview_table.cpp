// test_preview_table.cpp — the two things a table cannot get right without a
// real view: keeping its place when a row is republished, and letting a range of
// rows be checked as one action.
//
// Both were reported from the window: clicking a checkbox threw the list back to
// the top, and there was no way to select several rows. The cause of the first is
// that every checkbox click rebuilt the row list with beginResetModel(); a
// QTableView drops its scroll position and current row on a reset. The cause of
// the second was SingleSelection on a list whose checkboxes are the payload.
#include "ui/bridge.h"
#include "ui/widgets_window.h"

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QThread>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace table_test {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

inline int& failures()
{
    static int count = 0;
    return count;
}

inline void reportFailure(const char* file, int line, const char* expr)
{
    ++failures();
    std::printf("[ FAIL ] %s:%d: %s\n", file, line, expr);
}

inline int runAll()
{
    for (const TestCase& test : registry())
    {
        std::printf("[ RUN  ] %s\n", test.name);
        std::fflush(stdout);
        const int before = failures();
        test.fn();
        if (failures() == before)
            std::printf("[  OK  ] %s\n", test.name);
    }
    const int total = failures();
    if (total == 0)
        std::printf("[ PASS ] all %zu tests\n", registry().size());
    else
        std::printf("[ FAIL ] %d failed check(s) across %zu tests\n", total, registry().size());
    return total == 0 ? 0 : 1;
}

} // namespace table_test

#define TEST_CASE_IMPL2(name, counter)                                                        \
    static void name##_##counter();                                                           \
    static const bool name##_##counter##_registered = [] {                                     \
        ::table_test::registry().push_back({#name " #" #counter, name##_##counter});           \
        return true;                                                                           \
    }();                                                                                       \
    static void name##_##counter()

#define TEST_CASE_IMPL(name, counter) TEST_CASE_IMPL2(name, counter)
#define TEST_CASE(name) TEST_CASE_IMPL(name, __COUNTER__)

#define CHECK(expr)                                                                           \
    do {                                                                                      \
        if (!(expr))                                                                          \
            ::table_test::reportFailure(__FILE__, __LINE__, #expr);                            \
    } while (false)

#define CHECK_EQ(actual, expected)                                                            \
    do {                                                                                      \
        const auto& a_ = (actual);                                                            \
        const auto& e_ = (expected);                                                          \
        if (!(a_ == e_))                                                                      \
            ::table_test::reportFailure(__FILE__, __LINE__, #actual " == " #expected);         \
    } while (false)

namespace {

void pump(int ms)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms)
    {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(5);
    }
}

// One real window over a real Bridge. Enough files that the table scrolls, which
// is what makes "the list jumped to the top" observable.
struct Harness
{
    explicit Harness(int files = 40)
    {
        QDir().mkpath(m_temp.path());
        for (int i = 0; i < files; ++i)
        {
            const QString name = QStringLiteral("file-%1.txt").arg(i, 3, 10, QLatin1Char('0'));
            QFile file(m_temp.path() + QLatin1Char('/') + name);
            if (file.open(QIODevice::WriteOnly))
                file.write("x");
        }
        bridge.SetDataDir(m_temp.path().toStdWString());
        bridge.setFolder(m_temp.path(), false);
        window = new rename_widgets::Window(&bridge);
        window->resize(900, 420);
        window->show();
        table = window->findChild<QTableView*>();
        pump(150);
    }

    ~Harness() { delete window; }

    rename_qml::PreviewModel* model() { return bridge.previewModel(); }

    bool checked(int row)
    {
        return model()->index(row, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked;
    }

    void mouse(QEvent::Type type, const QPoint& pos, Qt::MouseButton button,
               Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        const QPointF global = table->viewport()->mapToGlobal(pos);
        QMouseEvent event(type, QPointF(pos), global, button, buttons, mods);
        QApplication::sendEvent(table->viewport(), &event);
    }

    // Press and release in one cell: the gesture the checkbox column reacts to.
    void click(const QModelIndex& index, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        const QPoint pos = table->visualRect(index).center();
        mouse(QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton, mods);
        mouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton, mods);
        pump(60);
    }

    QTemporaryDir m_temp;
    rename_qml::Bridge bridge;
    rename_widgets::Window* window = nullptr;
    QTableView* table = nullptr;
};

} // namespace

TEST_CASE(RepublishUpdatesOnlyTheChangedRows)
{
    // The model is rebuilt from the presenter on every toggle; when the ids still
    // line up that must be a dataChanged() over the changed rows, not a reset.
    rename_qml::PreviewModel model;
    std::vector<rename_ui::Row> rows(3);
    for (int i = 0; i < 3; ++i)
    {
        rows[static_cast<std::size_t>(i)].id = std::to_string(i + 1);
        rows[static_cast<std::size_t>(i)].originalLeaf = L"alpha.txt";
        rows[static_cast<std::size_t>(i)].targetLeaf = L"beta.txt";
    }
    model.setRows(rows);

    int resets = 0;
    int changes = 0;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged, [&] { ++changes; });

    std::vector<rename_ui::Row> updated = rows;
    updated[1].selected = false;
    model.setRows(updated);

    CHECK_EQ(resets, 0);
    CHECK_EQ(changes, 1);
    CHECK_EQ(model.index(1, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
    CHECK_EQ(model.index(0, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));

    // A different input set is not an in-place update: rows were added, removed
    // or reordered, and the view has to be rebuilt.
    std::vector<rename_ui::Row> other = rows;
    other.erase(other.begin());
    model.setRows(other);
    CHECK_EQ(resets, 1);
}

TEST_CASE(CheckboxClickKeepsTheListPosition)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() > 12);
    if (!h.table || model->rowCount() <= 12)
        return;

    QScrollBar* bar = h.table->verticalScrollBar();
    CHECK(bar->maximum() > 0);
    bar->setValue(bar->maximum());
    pump(30);
    const int scroll = bar->value();

    const int row = h.table->rowAt(4);
    CHECK(row >= 0);
    if (row < 0)
        return;
    const bool before = h.checked(row);

    int resets = 0;
    QObject::connect(h.model(), &QAbstractItemModel::modelReset, [&] { ++resets; });

    h.click(model->index(row, 0));

    CHECK_EQ(resets, 0);            // no model reset: that is what moved the list
    CHECK_EQ(h.checked(row), !before);
    CHECK_EQ(bar->value(), scroll);  // the list stayed where the user left it
}

TEST_CASE(SpaceTogglesTheSelectedRows)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() >= 6);
    if (!h.table || model->rowCount() < 6)
        return;

    QItemSelectionModel* selection = h.table->selectionModel();
    selection->select(QItemSelection(model->index(1, 0),
                                     model->index(3, model->columnCount() - 1)),
                      QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    h.table->setFocus(Qt::MouseFocusReason);

    const bool before = h.checked(2);
    QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
    QApplication::sendEvent(h.table, &space);
    pump(60);

    for (int row = 1; row <= 3; ++row)
        CHECK_EQ(h.checked(row), !before);
    CHECK_EQ(h.checked(0), before);
    CHECK_EQ(h.checked(4), before);
}

TEST_CASE(CtrlClickAddsARowToTheSelection)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() >= 8);
    if (!h.table || model->rowCount() < 8)
        return;

    // ExtendedSelection is what makes a region selectable at all; a Ctrl-click is
    // a second row added to the selection rather than a replacement.
    CHECK(h.table->selectionMode() == QAbstractItemView::ExtendedSelection);
    const bool before = h.checked(3);

    // Column 1 so the clicks are plain row selection, not checkbox toggles.
    h.click(model->index(0, 1));
    h.click(model->index(3, 1), Qt::ControlModifier);

    CHECK_EQ(h.table->selectionModel()->selectedRows().size(), 2);
    CHECK_EQ(h.checked(3), before);
}

TEST_CASE(CheckboxClickTogglesTheSelectedRange)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() >= 8);
    if (!h.table || model->rowCount() < 8)
        return;

    h.table->selectionModel()->select(
        QItemSelection(model->index(2, 0), model->index(5, model->columnCount() - 1)),
        QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    const bool before = h.checked(3);
    h.click(model->index(3, 0));

    for (int row = 2; row <= 5; ++row)
        CHECK_EQ(h.checked(row), !before);
    CHECK_EQ(h.checked(1), before);
    CHECK_EQ(h.checked(6), before);
}

TEST_CASE(DraggingSelectsRowsWithoutTogglingThem)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() >= 8);
    if (!h.table || model->rowCount() < 8)
        return;

    const bool before = h.checked(0);
    const QPoint from = h.table->visualRect(model->index(0, 0)).center();
    const QPoint to = h.table->visualRect(model->index(4, 0)).center();

    h.mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    h.mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    h.mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    pump(60);

    CHECK(h.table->selectionModel()->selectedRows().size() >= 2);
    // Selecting a range is not toggling it: every checkbox keeps its state.
    for (int row = 0; row < model->rowCount(); ++row)
        CHECK_EQ(h.checked(row), before);
}

TEST_CASE(SelectAllTogglesFromItsWholeWidth)
{
    Harness h;
    QCheckBox* box = h.window->findChild<QCheckBox*>(QStringLiteral("selectAll"));
    CHECK(box != nullptr);
    if (!box)
        return;

    // The box is painted centred inside a widget wider than the indicator.
    // Clicking the right edge used to miss because QCheckBox hit-tests only the
    // style's indicator rect, so both edges have to toggle.
    const QPoint edges[] = {QPoint(box->width() - 1, box->height() / 2),
                            QPoint(1, box->height() / 2)};
    for (const QPoint& point : edges)
    {
        const bool before = box->isChecked();
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), box->mapToGlobal(point),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), box->mapToGlobal(point),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(box, &press);
        QApplication::sendEvent(box, &release);
        CHECK_EQ(box->isChecked(), !before);
    }
}

TEST_CASE(CheckboxClickKeepsTheCurrentRow)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() > 12);
    if (!h.table || model->rowCount() <= 12)
        return;

    QScrollBar* bar = h.table->verticalScrollBar();
    bar->setValue(bar->maximum());
    pump(30);
    const int scroll = bar->value();

    const int row = h.table->rowAt(6);
    CHECK(row > 0);
    if (row <= 0)
        return;

    h.click(model->index(row, 0));

    // The clicked row is the current row, and the list did not scroll back to 0.
    CHECK(h.table->currentIndex().isValid());
    CHECK_EQ(h.table->currentIndex().row(), row);
    CHECK_EQ(bar->value(), scroll);
}

TEST_CASE(ResetKeepsTheCurrentRowAndScroll)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() > 20);
    if (!h.table || model->rowCount() <= 20)
        return;

    QScrollBar* bar = h.table->verticalScrollBar();
    bar->setValue(bar->maximum());
    pump(30);
    const int scroll = bar->value();

    // A row near the bottom of the viewport, so "is it still visible" is a real
    // question after the list gets shorter.
    const int row = h.table->rowAt(8);
    CHECK(row > 0);
    if (row <= 0)
        return;
    h.table->selectionModel()->setCurrentIndex(
        model->index(row, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    h.table->selectionModel()->select(
        QItemSelection(model->index(row, 0), model->index(row + 1, model->columnCount() - 1)),
        QItemSelectionModel::Select | QItemSelectionModel::Rows);
    const QString currentId = model->index(row, 0).data(rename_qml::PreviewModel::IdRole).toString();

    int resets = 0;
    QObject::connect(model, &QAbstractItemModel::modelReset, [&] { ++resets; });

    // Uncheck a row above the current one, then show only the selected rows: the
    // visible set shrinks, the model has to reset, and the view keeps its place.
    const QString aboveId = model->index(0, 0).data(rename_qml::PreviewModel::IdRole).toString();
    h.bridge.setRowsSelected(QStringList{aboveId}, false);
    h.bridge.setFilter(QStringLiteral("selected"));
    pump(60);

    CHECK_EQ(resets, 1);
    CHECK(h.table->currentIndex().isValid());
    CHECK_EQ(h.table->currentIndex().data(rename_qml::PreviewModel::IdRole).toString(), currentId);
    CHECK_EQ(bar->value(), qMin(scroll, bar->maximum()));
}

TEST_CASE(ShiftClickOnACheckboxTogglesTheRange)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() >= 10);
    if (!h.table || model->rowCount() < 10)
        return;

    // Anchor on row 2, then Shift-click row 6: the span is selected and toggled
    // in one go. Only the event carries Shift — the platform keyboard state (what
    // Qt's own shift-click reads) has no modifier here.
    h.click(model->index(2, 0));
    const bool before = h.checked(6);
    const bool outside = h.checked(1);
    h.click(model->index(6, 0), Qt::ShiftModifier);

    CHECK_EQ(h.table->selectionModel()->selectedRows().size(), 5);
    for (int row = 2; row <= 6; ++row)
        CHECK_EQ(h.checked(row), !before);
    CHECK_EQ(h.checked(1), outside);
    CHECK_EQ(h.checked(7), outside);
}

TEST_CASE(ShiftClickUpwardsTogglesTheRange)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() >= 10);
    if (!h.table || model->rowCount() < 10)
        return;

    h.click(model->index(6, 0));
    const bool before = h.checked(2);
    h.click(model->index(2, 0), Qt::ShiftModifier);

    CHECK_EQ(h.table->selectionModel()->selectedRows().size(), 5);
    for (int row = 2; row <= 6; ++row)
        CHECK_EQ(h.checked(row), !before);
}

TEST_CASE(CtrlClickOnACheckboxTogglesOnlyThatRow)
{
    Harness h;
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK(model->rowCount() >= 8);
    if (!h.table || model->rowCount() < 8)
        return;

    h.click(model->index(1, 0));
    const bool other = h.checked(2);
    const bool clicked = h.checked(4);
    h.click(model->index(4, 0), Qt::ControlModifier);

    // Ctrl-click is not a range: it toggles just the row it landed on.
    CHECK_EQ(h.checked(2), other);
    CHECK_EQ(h.checked(4), !clicked);
}

TEST_CASE(ANewListStartsAtTheTop)
{
    Harness h;
    CHECK(h.table != nullptr);
    if (!h.table)
        return;

    QScrollBar* bar = h.table->verticalScrollBar();
    bar->setValue(bar->maximum());
    pump(30);
    CHECK(bar->value() > 0);

    // A different set of items shares no id with the old list, so the old offset
    // means nothing and the new list has to start at the top.
    const QString folder = h.bridge.currentFolder();
    const QStringList names = QDir(folder).entryList(QDir::Files, QDir::Name);
    CHECK(!names.isEmpty());
    if (names.isEmpty())
        return;
    h.bridge.setSelection(QStringList{folder + QLatin1Char('/') + names.first()}, false);
    pump(60);

    CHECK_EQ(h.bridge.previewModel()->rowCount(), 1);
    CHECK_EQ(bar->value(), 0);
}

TEST_CASE(SelectAllOverALargeListRepaintsOnce)
{
    // 800 items: the select-all box used to rebuild the row list once per row and
    // emit one dataChanged per row. Both are now one pass and one signal, which is
    // what keeps the window responsive on a big folder.
    Harness h(800);
    QAbstractItemModel* model = h.model();
    CHECK(h.table != nullptr);
    CHECK_EQ(model->rowCount(), 800);
    if (!h.table || model->rowCount() != 800)
        return;

    pump(200); // let the rule debounce settle before counting

    int changes = 0;
    int resets = 0;
    QObject::connect(model, &QAbstractItemModel::dataChanged, [&] { ++changes; });
    QObject::connect(model, &QAbstractItemModel::modelReset, [&] { ++resets; });

    h.bridge.selectAll(false);
    CHECK_EQ(changes, 1);
    CHECK_EQ(resets, 0);
    CHECK(!h.checked(0));
    CHECK(!h.checked(799));

    changes = 0;
    h.bridge.selectAll(true);
    CHECK_EQ(changes, 1);
    CHECK(h.checked(0));
    CHECK(h.checked(799));
}

int main(int argc, char** argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    return table_test::runAll();
}
