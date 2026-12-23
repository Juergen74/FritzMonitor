#pragma once

#include <QIconEngine>
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>

#include <utility>

class PhoneTrayIcon final : public QIconEngine
{
public:
    explicit PhoneTrayIcon(QString themeIconName = {})
        : themeIconName(std::move(themeIconName))
    {
    }

    QString iconName() override
    {
        return themeIconName;
    }

    QIconEngine *clone() const override
    {
        return new PhoneTrayIcon(*this);
    }

    QList<QSize> availableSizes(QIcon::Mode, QIcon::State) override
    {
        return {{16, 16}, {22, 22}, {24, 24}, {32, 32}, {48, 48}, {64, 64}};
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, result.rect(), mode, state);
        return result;
    }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode, QIcon::State) override
    {
        const qreal side = qMin(rect.width(), rect.height());
        QSvgRenderer renderer(QStringLiteral(":/icons/phone.svg"));
        renderer.render(painter, QRectF(rect.x() + (rect.width() - side) / 2,
                                        rect.y() + (rect.height() - side) / 2,
                                        side, side));
    }

private:
    QString themeIconName;
};
