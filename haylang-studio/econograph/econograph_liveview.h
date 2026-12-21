// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Live DataFrame views. The table uses a real model so a refresh updates the
// existing widget instead of rebuilding a QTableWidget; the chart keeps its
// widget and only replaces the projected series. Both follow the versioned
// publications of ModelRuntime.

#include "econograph_engine.h"

#include <QAbstractTableModel>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QPlainTextEdit;
class QTableView;
class QTimer;
class DataChartView;

namespace econograph {

class GraphCanvas;
class ModelRuntime;

class DataFrameTableModel : public QAbstractTableModel {
public:
    explicit DataFrameTableModel(QObject* parent = nullptr);
    void setFrame(const PortValue& value, int maxRows = -1);
    void clear();

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index,
                  int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

private:
    QStringList columns_;
    QVector<QStringList> rows_;
};

QWidget* createLiveDataFrameView(GraphCanvas* source, int nodeId, int port,
                                 const QString& title, bool chart,
                                 int maxRows = 5000);

QWidget* createLiveTextView(GraphCanvas* source, int nodeId, int port,
                            const QString& title, bool wrap = false);

class LiveTextView : public QWidget {
public:
    LiveTextView(GraphCanvas* source, int nodeId, int port,
                 const QString& title, bool wrap = false,
                 QWidget* parent = nullptr);

protected:
    void changeEvent(QEvent* event) override;

private:
    void applyText();
    void updateStatus();

    QPointer<GraphCanvas> source_;
    QPointer<ModelRuntime> runtime_;
    int nodeId_ = -1;
    int port_ = 0;
    QString title_;
    bool wrap_ = false;
    quint64 lastVersion_ = 0;
    QLabel* heading_ = nullptr;
    QLabel* status_ = nullptr;
    QPlainTextEdit* text_ = nullptr;
};

class LiveDataFrameView : public QWidget {
public:
    LiveDataFrameView(GraphCanvas* source, int nodeId, int port,
                      const QString& title, bool chart,
                      QWidget* parent = nullptr, int maxRows = 5000);

protected:
    void changeEvent(QEvent* event) override;

private:
    void applyFrame();
    void updateStatus();
    void exportAllDataViaDaemon();
    void setInterval(int milliseconds);
    void loadInterval();
    void saveInterval(int milliseconds) const;
    QString settingsKey() const;

    QPointer<GraphCanvas> source_;
    QPointer<ModelRuntime> runtime_;
    QPointer<QTimer> timer_;
    int nodeId_ = -1;
    int port_ = 0;
    QString title_;
    bool chartMode_ = false;
    int maxRows_ = 5000;
    int intervalMs_ = 0;
    quint64 lastVersion_ = 0;
    bool manualPending_ = false;

    QLabel* heading_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* note_ = nullptr;
    QComboBox* styleBox_ = nullptr;
    QComboBox* intervalBox_ = nullptr;
    QPushButton* refreshButton_ = nullptr;
    QTableView* table_ = nullptr;
    DataFrameTableModel* model_ = nullptr;
    DataChartView* chart_ = nullptr;
    QStringList appliedColumns_;
};

} // namespace econograph
