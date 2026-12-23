#include "PhoneTrayIcon.h"

#include <QApplication>
#include <QIcon>
#include <QImage>
#include <QSvgRenderer>

#include <iostream>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QSvgRenderer renderer(QStringLiteral(":/icons/phone.svg"));
    if (!renderer.isValid()) {
        std::cerr << "Bundled SVG could not be loaded\n";
        return 1;
    }

    QIcon fallback(new PhoneTrayIcon);
    QIcon themed(new PhoneTrayIcon(QStringLiteral("xsi-call-start-symbolic")));
    if (!fallback.name().isEmpty() || themed.name() != QStringLiteral("xsi-call-start-symbolic")) {
        std::cerr << "Unexpected tray icon name\n";
        return 1;
    }

    for (const qreal scale : {1.0, 2.0}) {
        const auto pixmap = fallback.pixmap(QSize(24, 24), scale);
        const int size = 24 * scale;
        if (pixmap.size() != QSize(size, size) || pixmap.devicePixelRatio() != scale) {
            std::cerr << "Unexpected tray icon size\n";
            return 1;
        }

        QImage expected(size, size, QImage::Format_ARGB32_Premultiplied);
        expected.fill(Qt::transparent);
        QPainter painter(&expected);
        renderer.render(&painter, QRectF(0, 0, size, size));
        painter.end();
        QRect bounds;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
                if (expected.pixelColor(x, y).alpha() != 0)
                    bounds |= QRect(x, y, 1, 1);
        expected.setDevicePixelRatio(scale);
        if (pixmap.toImage().convertToFormat(expected.format()) != expected || bounds.isEmpty() ||
            bounds.width() > 20 * scale || bounds.height() > 20 * scale) {
            std::cerr << "Fallback does not render the bundled SVG\n";
            return 1;
        }
    }
}
