// econograph_codeeditor.h — CodeEditor + HayashiHighlighter (extracted from editor plugin)
// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QFrame>
#include <QFont>
#include <QFontDatabase>
#include <QJsonObject>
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

#include "econograph_theme.h"

struct CodeEditorPalette {
    QColor background;
    QColor text;
    QColor gutterBackground;
    QColor gutterText;
    QColor currentLine;
    QColor keyword;
    QColor directive;
    QColor comment;
    QColor string;
    QColor number;
    QFont font;
};

inline QColor codeEditorStyleColor(const QJsonObject& style, const char* key,
                                   const QColor& fallback) {
    const QJsonValue value = style.value(QString::fromLatin1(key));
    if (!value.isString()) return fallback;
    const QColor color(value.toString());
    return color.isValid() ? color : fallback;
}

inline QString codeEditorCssColor(const QColor& color) {
    if (color.alpha() == 255) return color.name(QColor::HexRgb);
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

inline CodeEditorPalette codeEditorPalette(const QJsonObject& style,
                                           const QPalette& palette) {
    const bool dark = palette.color(QPalette::Base).lightness() < 128;
    CodeEditorPalette out;
    out.background = codeEditorStyleColor(
        style, "background", palette.color(QPalette::Base));
    out.text = codeEditorStyleColor(
        style, "text", palette.color(QPalette::Text));
    out.gutterBackground = codeEditorStyleColor(
        style, "gutterBackground",
        dark ? QColor("#161b22") : QColor("#eef0f3"));
    out.gutterText = codeEditorStyleColor(
        style, "gutterText",
        dark ? QColor("#484f58") : QColor("#8a8f98"));
    out.currentLine = codeEditorStyleColor(
        style, "currentLine",
        dark ? QColor("#1e293b") : QColor("#eef2ff"));
    out.keyword = codeEditorStyleColor(
        style, "keyword",
        dark ? QColor("#7aa2f7") : QColor("#1d4ed8"));
    out.directive = codeEditorStyleColor(
        style, "directive",
        dark ? QColor("#bb9af7") : QColor("#7e22ce"));
    out.comment = codeEditorStyleColor(
        style, "comment",
        dark ? QColor("#6b7280") : QColor("#6e7781"));
    out.string = codeEditorStyleColor(
        style, "string",
        dark ? QColor("#9ece6a") : QColor("#15803d"));
    out.number = codeEditorStyleColor(
        style, "number",
        dark ? QColor("#e0af68") : QColor("#b45309"));

    const QFont fixedFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QString family = style.value(QStringLiteral("fontFamily"))
                         .toString(fixedFont.family());
    if (family.isEmpty()) family = fixedFont.family();
    int pointSize = style.value(QStringLiteral("fontSize")).toInt(0);
    if (pointSize <= 0)
        pointSize = fixedFont.pointSize() > 0 ? fixedFont.pointSize() : 10;
    out.font = QFont(family);
    out.font.setStyleHint(QFont::Monospace);
    out.font.setPointSize(pointSize);
    return out;
}

class HayashiHighlighter : public QSyntaxHighlighter {
public:
    explicit HayashiHighlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) {
        applyAppearance(QJsonObject{}, QApplication::palette());
    }

    void applyTheme(const QPalette& palette) {
        applyAppearance(QJsonObject{}, palette);
    }

    void applyAppearance(const QJsonObject& style, const QPalette& palette) {
        applyPalette(codeEditorPalette(style, palette));
    }

    void applyPalette(const CodeEditorPalette& palette) {
        keyword_ = palette.keyword;
        directive_ = palette.directive;
        comment_ = palette.comment;
        string_ = palette.string;
        number_ = palette.number;
        rehighlight();
    }

protected:
    void highlightBlock(const QString& text) override {
        // Locate strings and comments first so directives, keywords and
        // numbers inside them are never highlighted as code.
        QVector<QPair<int, int>> strings;
        QVector<QPair<int, int>> comments;
        int i = 0;
        while (i < text.size()) {
            const QChar c = text.at(i);
            if (c == QLatin1Char('"')) {
                const int start = i++;
                while (i < text.size()) {
                    if (text.at(i) == QLatin1Char('\\')) {
                        i += 2;
                    } else if (text.at(i) == QLatin1Char('"')) {
                        ++i;
                        break;
                    } else {
                        ++i;
                    }
                }
                strings.append({start, qMin(i, int(text.size())) - start});
            } else if (c == QLatin1Char('#')) {
                comments.append({i, int(text.size()) - i});
                break;
            } else {
                ++i;
            }
        }
        QString masked = text;
        auto mask = [&masked](int start, int length) {
            for (int k = start; k < start + length && k < masked.size(); ++k)
                if (masked.at(k) != QLatin1Char('\n'))
                    masked[k] = QLatin1Char(' ');
        };
        for (const auto& range : strings) mask(range.first, range.second);
        for (const auto& range : comments) mask(range.first, range.second);

        static const QRegularExpression keywordRe(QStringLiteral(
            "\\b(?:load|save|sample|keep|drop|reg|ols|ivreg|2sls|gmm|"
            "logit|probit|arma|arima|let|const|fn|return|if|else|while|for|"
            "in|break|continue|match|try|catch|import|as|only|quietly|"
            "capture|timer|print|plot|summary|test|generate|replace|mutate|"
            "filter|sort|group_by|select|rename|pivot_longer|pivot_wider|"
            "true|false|nil)\\b"));
        static const QRegularExpression directiveRe(QStringLiteral(
            "@(?:[A-Za-z_][A-Za-z0-9_]*|\\[[A-Za-z_][A-Za-z0-9_]*\\])"));
        static const QRegularExpression numberRe(QStringLiteral(
            "\\b(?:[0-9]+(?:\\.[0-9]+)?|\\.[0-9]+)\\b"));

        QTextCharFormat keywordFormat;
        keywordFormat.setForeground(keyword_);
        auto it = keywordRe.globalMatch(masked);
        while (it.hasNext()) {
            const auto match = it.next();
            setFormat(match.capturedStart(0), match.capturedLength(0), keywordFormat);
        }

        QTextCharFormat directiveFormat;
        directiveFormat.setForeground(directive_);
        directiveFormat.setFontWeight(QFont::Bold);
        it = directiveRe.globalMatch(masked);
        while (it.hasNext()) {
            const auto match = it.next();
            setFormat(match.capturedStart(0), match.capturedLength(0), directiveFormat);
        }

        QTextCharFormat numberFormat;
        numberFormat.setForeground(number_);
        it = numberRe.globalMatch(masked);
        while (it.hasNext()) {
            const auto match = it.next();
            setFormat(match.capturedStart(0), match.capturedLength(0), numberFormat);
        }

        QTextCharFormat stringFormat;
        stringFormat.setForeground(string_);
        for (const auto& range : strings)
            setFormat(range.first, range.second, stringFormat);
        QTextCharFormat commentFormat;
        commentFormat.setForeground(comment_);
        commentFormat.setFontItalic(true);
        for (const auto& range : comments)
            setFormat(range.first, range.second, commentFormat);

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
            bool inComment = false;
            for (const auto& range : comments)
                if (start >= range.first && start < range.first + range.second)
                    inComment = true;
            if (inComment) continue;
            QTextCharFormat gap;
            gap.setFontLetterSpacingType(QFont::AbsoluteSpacing);
            gap.setFontLetterSpacing(10);
            setFormat(start - 1, 1, gap);
        }
    }

private:
    QColor keyword_;
    QColor directive_;
    QColor comment_;
    QColor string_;
    QColor number_;
};

class CodeEditor : public QPlainTextEdit {
public:
    explicit CodeEditor(QWidget* parent = nullptr);
    // Applies project-level editor colors/font (graph style.editor). Missing
    // keys fall back to the active palette and system fixed font.
    void applyAppearance(const QJsonObject& style);

    int gutterWidth() const;
    void paintGutter(QPaintEvent* event, QWidget* area);

protected:
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void updateGutterWidth();
    void updateGutter(const QRect& rect, int dy);
    void markCurrentLine();

    class GutterArea* gutter_;
    HayashiHighlighter* highlighter_ = nullptr;
    QJsonObject appearanceStyle_;
    CodeEditorPalette palette_;
    bool applyingAppearance_ = false;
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
    highlighter_ = new HayashiHighlighter(document());

    connect(this, &QPlainTextEdit::blockCountChanged, this,
            [this] { updateGutterWidth(); });
    connect(this, &QPlainTextEdit::updateRequest, this,
            [this](const QRect& rect, int dy) { updateGutter(rect, dy); });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this,
            [this] { markCurrentLine(); });

    updateGutterWidth();
    applyAppearance(QJsonObject{});
}

inline void CodeEditor::applyAppearance(const QJsonObject& style) {
    if (applyingAppearance_) return;
    applyingAppearance_ = true;
    appearanceStyle_ = style;
    const QJsonObject effective =
        econograph::theme::mergedAppearance("editor", style);
    palette_ = codeEditorPalette(effective, palette());
    setFont(palette_.font);
    setStyleSheet(
        QStringLiteral("QPlainTextEdit { background: %1; color: %2; border: none; }")
            .arg(codeEditorCssColor(palette_.background),
                 codeEditorCssColor(palette_.text)));
    if (highlighter_) highlighter_->applyPalette(palette_);
    markCurrentLine();
    updateGutterWidth();
    if (gutter_) gutter_->update();
    viewport()->update();
    applyingAppearance_ = false;
}

inline void CodeEditor::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    if (event && event->type() == QEvent::PaletteChange) {
        applyAppearance(appearanceStyle_);
        markCurrentLine();
        if (gutter_) gutter_->update();
        viewport()->update();
    }
}

inline int CodeEditor::gutterWidth() const {
    int digits = 1;
    for (int max = qMax(1, blockCount()); max >= 10; max /= 10)
        ++digits;
    return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

inline void CodeEditor::paintGutter(QPaintEvent* event, QWidget* area) {
    QPainter painter(area);
    painter.fillRect(event->rect(), palette_.gutterBackground);

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            QString number = QString::number(blockNumber + 1);
            painter.setPen(palette_.gutterText);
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
    if (gutter_) gutter_->setFixedWidth(gutterWidth());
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
    sel.format.setBackground(palette_.currentLine);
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
                const bool dark = palette_.background.lightness() < 128;
                painter.setPen(QPen(dark ? QColor(255, 255, 255, 90)
                                         : QColor(0, 0, 0, 70), 1));
                painter.setBrush(color);
                painter.drawRoundedRect(swatch, 1.5, 1.5);
            }
        }
        block = block.next();
        top = bottom;
    }
}
