// econograph_codeeditor.h — CodeEditor + HayashiHighlighter (extracted from editor plugin)
// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QFrame>
#include <QFont>
#include <QFontDatabase>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QVector>
#include <QWidget>

class HayashiHighlighter : public QSyntaxHighlighter {
public:
    explicit HayashiHighlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) {
        Rule rule;
        rule.pattern = QRegularExpression(QStringLiteral(
            "\\b(load|save|sample|keep|drop|reg|ols|ivreg|2sls|gmm|"
            "logit|probit|arma|arima|let|print|plot|summary|test)\\b"));
        rule.format.setForeground(QColor("#7aa2f7"));
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral(
            "@(?:MACRO|LOAD_MACRO)\\b|@\\[[A-Za-z_][A-Za-z0-9_]*\\]"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#bb9af7"));
        rule.format.setFontWeight(QFont::Bold);
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("#[^\\n]*"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#6b7280"));
        rule.format.setFontItalic(true);
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("\"[^\"]*\""));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#9ece6a"));
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("\\b[0-9]+(\\.[0-9]+)?\\b"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#e0af68"));
        rules_.append(rule);

        // Highlight @IN/@OU
        rule.pattern = QRegularExpression(QStringLiteral("@(IN|OU)\\[[0-9]+\\]"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#f7768e"));
        rule.format.setFontWeight(QFont::Bold);
        rules_.append(rule);
    }

protected:
    void highlightBlock(const QString& text) override {
        for (const auto& rule : rules_) {
            auto it = rule.pattern.globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                setFormat(match.capturedStart(0), match.capturedLength(0), rule.format);
            }
        }
        // Reserve a small inline gap before a quoted hex color so the
        // painted swatch never covers the preceding character.
        static const QRegularExpression colorString(QStringLiteral(
            "\"#(?:[0-9A-Fa-f]{3}|[0-9A-Fa-f]{4}|[0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})\""));
        auto colors = colorString.globalMatch(text);
        while (colors.hasNext()) {
            const auto match = colors.next();
            const int start = match.capturedStart(0);
            if (start <= 0) continue;
            if (text.at(start - 1).isSpace()) continue;
            QTextCharFormat gap;
            gap.setFontLetterSpacingType(QFont::AbsoluteSpacing);
            gap.setFontLetterSpacing(10);
            setFormat(start - 1, 1, gap);
        }
    }

private:
    struct Rule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };
    QVector<Rule> rules_;
};

class CodeEditor : public QPlainTextEdit {
public:
    explicit CodeEditor(QWidget* parent = nullptr);

    int gutterWidth() const;
    void paintGutter(QPaintEvent* event, QWidget* area);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void updateGutterWidth();
    void updateGutter(const QRect& rect, int dy);
    void markCurrentLine();

    class GutterArea* gutter_;
};

class GutterArea : public QWidget {
public:
    explicit GutterArea(CodeEditor* editor)
        : QWidget(editor), editor_(editor) {
        setFixedWidth(editor->gutterWidth());
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        editor_->paintGutter(event, this);
    }

private:
    CodeEditor* editor_;
};

inline CodeEditor::CodeEditor(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setFrameStyle(QFrame::NoFrame);
    setLineWrapMode(QPlainTextEdit::NoWrap);

    gutter_ = new GutterArea(this);

    connect(this, &QPlainTextEdit::blockCountChanged, this,
            [this] { updateGutterWidth(); });
    connect(this, &QPlainTextEdit::updateRequest, this,
            [this](const QRect& rect, int dy) { updateGutter(rect, dy); });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this,
            [this] { markCurrentLine(); });

    updateGutterWidth();
    markCurrentLine();
}

inline int CodeEditor::gutterWidth() const {
    int digits = 1;
    for (int max = qMax(1, blockCount()); max >= 10; max /= 10)
        ++digits;
    return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

inline void CodeEditor::paintGutter(QPaintEvent* event, QWidget* area) {
    QPainter painter(area);
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    painter.fillRect(event->rect(), dark ? QColor("#161b22") : QColor("#eef0f3"));

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            QString number = QString::number(blockNumber + 1);
            painter.setPen(dark ? QColor("#484f58") : QColor("#8a8f98"));
            painter.drawText(0, top, area->width() - 4, fontMetrics().height(),
                            Qt::AlignRight, number);
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++blockNumber;
    }
}

inline void CodeEditor::updateGutterWidth() {
    setViewportMargins(gutterWidth(), 0, 0, 0);
}

inline void CodeEditor::updateGutter(const QRect& rect, int dy) {
    if (dy) gutter_->scroll(0, dy);
    else gutter_->update(0, rect.y(), gutter_->width(), rect.height());
    if (rect.contains(viewport()->rect()))
        updateGutterWidth();
}

inline void CodeEditor::markCurrentLine() {
    QList<QTextEdit::ExtraSelection> selections;
    QTextEdit::ExtraSelection sel;
    sel.format.setBackground(palette().color(QPalette::Base).lightness() < 128
                                 ? QColor("#1e293b") : QColor("#eef2ff"));
    sel.format.setProperty(QTextFormat::FullWidthSelection, true);
    sel.cursor = textCursor();
    selections.append(sel);
    setExtraSelections(selections);
}

inline void CodeEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    QRect cr = contentsRect();
    gutter_->setGeometry(cr.left(), cr.top(), gutterWidth(), cr.height());
}

inline void CodeEditor::paintEvent(QPaintEvent* event) {
    QPlainTextEdit::paintEvent(event);
    static const QRegularExpression quoted(QStringLiteral("\"([^\"]*)\""));
    static const QRegularExpression hex(
        QStringLiteral("^#(?:[0-9A-Fa-f]{3}|[0-9A-Fa-f]{4}|[0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})$"));
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRect viewportRect = viewport()->rect();
    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    while (block.isValid() && top <= viewportRect.bottom()) {
        const int bottom = top + qRound(blockBoundingRect(block).height());
        if (block.isVisible() && bottom >= viewportRect.top()) {
            const QString text = block.text();
            auto it = quoted.globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                const QString colorText = match.captured(1);
                if (!hex.match(colorText).hasMatch()) continue;
                const QColor color(colorText);
                if (!color.isValid()) continue;
                QTextCursor cursor(block);
                cursor.setPosition(block.position() + match.capturedStart(0));
                const QRect rect = cursorRect(cursor);
                const int spaceWidth = fontMetrics().horizontalAdvance(QLatin1Char(' '));
                const int side = std::clamp(spaceWidth - 3, 5, 6);
                const int x = rect.left() - side - 2;
                const int y = rect.top() + (rect.height() - side) / 2;
                const QRectF swatch(x, y, side, side);
                if (x < 0 || !viewportRect.contains(swatch.toRect())) continue;
                painter.setPen(QPen(QColor(255, 255, 255, 90), 1));
                painter.setBrush(color);
                painter.drawRoundedRect(swatch, 1.5, 1.5);
            }
        }
        block = block.next();
        top = bottom;
    }
}
