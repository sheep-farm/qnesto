// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>

class QuoteService;
class ChartView;
class ComparisonChart;
class QStackedWidget;
class TickerTableModel;
class QSortFilterProxyModel;
class QTableView;
class QLabel;
class QLineEdit;
class QComboBox;
class QPushButton;
class QCheckBox;
class QToolButton;
class QTableWidget;

class QuoteWatchWidget : public QWidget {
    Q_OBJECT
public:
    explicit QuoteWatchWidget(QuoteService* service, QWidget* parent = nullptr);

    int selectedTickerId() const;
    QList<int> selectedTickerIds() const;
    bool selectTicker(int tickerId);
    bool selectTickers(const QList<int>& tickerIds);

signals:
    void hayashiRequested();

private slots:
    void reloadTable();
    void onSelectionChanged();
    void onChartUpdated(int tickerId, const QString& range);
    void onStatusChanged(const QString& message);
    void onErrorOccurred(const QString& message);
    void addTicker();
    void editTicker();
    void deleteTicker();
    void refreshNow();
    void rangeChanged();
    void modeChanged();
    void searchChanged(const QString& text);
    void showContextMenu(const QPoint& pos);
    void importCsv();
    void exportCsv();
    void backupDatabase();
    void openSettings();
    void showQualityReport();
    void exportPanelCsv();
    void importTickerList();

private:
    void refreshSelection(bool forceChart);
    void refreshComparisonChart(bool allowRequest = true);
    void updateDetailLabels();
    void loadChartForSelection(bool allowRequest = true);
    void updateActions();

    QuoteService* service_ = nullptr;

    TickerTableModel* model_ = nullptr;
    QSortFilterProxyModel* proxy_ = nullptr;
    QTableView* table_ = nullptr;

    QPushButton* addButton_ = nullptr;
    QPushButton* editButton_ = nullptr;
    QPushButton* deleteButton_ = nullptr;
    QPushButton* refreshButton_ = nullptr;
    QComboBox* rangeBox_ = nullptr;
    QComboBox* modeBox_ = nullptr;
    QCheckBox* adjustedCheck_ = nullptr;
    QCheckBox* logCheck_ = nullptr;
    QToolButton* optionsButton_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;

    QLabel* symbolLabel_ = nullptr;
    QLabel* nameLabel_ = nullptr;
    QLabel* priceLabel_ = nullptr;
    QLabel* changeLabel_ = nullptr;
    QLabel* metaLabel_ = nullptr;
    QWidget* comparisonPanel_ = nullptr;
    QLabel* comparisonTitleLabel_ = nullptr;
    QTableWidget* comparisonTable_ = nullptr;
    QLabel* qualityLabel_ = nullptr;
    QLabel* noteLabel_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QStackedWidget* plotStack_ = nullptr;
    ChartView* chart_ = nullptr;
    ComparisonChart* comparisonChart_ = nullptr;

    QString currentRange_ = QStringLiteral("1y");
    int displayedTickerId_ = -1;
    QString displayedRange_;
    bool suppressSelection_ = false;
    bool comparisonActive_ = false;
    QString displayedComparisonKey_;
    qint64 comparisonStart_ = 0;
    qint64 comparisonEnd_ = 0;
    int comparisonSeriesCount_ = 0;
};
