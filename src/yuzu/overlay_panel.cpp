// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>
#include <cstring>
#include <mutex>

#include <QCursor>
#include <QImage>
#include <QPainter>
#include <QRectF>

#include "yuzu/bootmanager.h"
#include "yuzu/overlay_panel.h"

namespace GameOverlay {

namespace {
// Read and written on the GUI thread only
qreal scale = 1.0;
} // namespace

qreal Scale() {
    return scale;
}

bool UpdateScale(const GRenderWindow& window) {
    const auto& screen = window.GetFramebufferLayout().screen;
    const qreal height = static_cast<qreal>(screen.bottom - screen.top);
    // In quarter steps, so a window resized by a few pixels draws nothing again
    const qreal next = (std::max)(1.0, std::floor(height / 720.0 * 4.0) / 4.0);
    if (next == scale) {
        return false;
    }
    scale = next;
    return true;
}

QImage NewImage(int width, int height) {
    QImage image{static_cast<int>(std::ceil(width * scale)),
                 static_cast<int>(std::ceil(height * scale)), QImage::Format_RGBA8888};
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);
    return image;
}

void Publish(Common::OverlayPanel& panel, const QImage* image) {
    std::scoped_lock lock{panel.mutex};
    if (!image) {
        if (panel.enabled) {
            panel.enabled = false;
            ++panel.version;
        }
        return;
    }
    panel.width = static_cast<u32>(image->width());
    panel.height = static_cast<u32>(image->height());
    panel.pixels.resize(static_cast<std::size_t>(image->sizeInBytes()));
    std::memcpy(panel.pixels.data(), image->constBits(),
                static_cast<std::size_t>(image->sizeInBytes()));
    panel.enabled = true;
    ++panel.version;
}

bool Shown(Common::OverlayPanel& panel) {
    std::scoped_lock lock{panel.mutex};
    return panel.enabled;
}

Cursor CursorOn(Common::OverlayPanel& panel, const GRenderWindow& window) {
    const auto& layout = window.GetFramebufferLayout();
    Common::OverlayRect place{};
    {
        std::scoped_lock lock{panel.mutex};
        place = Common::PlaceOverlayPanel(
            panel, static_cast<float>(layout.screen.left), static_cast<float>(layout.screen.top),
            static_cast<float>(layout.screen.right), static_cast<float>(layout.screen.bottom));
    }
    // The panel is drawn at its image's size, in the framebuffer's pixels
    const qreal ratio = window.devicePixelRatioF();
    const QPointF logical = window.mapFromGlobal(QCursor::pos());
    const qreal x = logical.x() * ratio - place.x;
    const qreal y = logical.y() * ratio - place.y;
    const bool inside = x >= 0 && y >= 0 && x < place.width && y < place.height;
    return {QPoint(static_cast<int>(std::floor(x / scale)),
                   static_cast<int>(std::floor(y / scale))),
            inside};
}

namespace Style {

QFont TextFont() {
    QFont font;
    font.setPixelSize(13);
    return font;
}

QFont LabelFont() {
    QFont font;
    font.setPixelSize(12);
    font.setBold(true);
    return font;
}

QFont SmallFont() {
    QFont font;
    font.setPixelSize(11);
    font.setBold(true);
    return font;
}

void Pill(QPainter& painter, const QRectF& rect, const QColor& fill) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawRoundedRect(rect, rect.height() / 2.0, rect.height() / 2.0);
}

void Switch(QPainter& painter, const QRectF& rect, bool on, bool locked) {
    QColor track = on ? QColor(45, 160, 80, 230) : QColor(255, 255, 255, 45);
    if (locked) {
        track.setAlpha(110);
    }
    Pill(painter, rect, track);
    const qreal knob = rect.height() - 4;
    const qreal x = on ? rect.right() - 2 - knob : rect.left() + 2;
    painter.setBrush(locked ? QColor(230, 230, 230, 150) : QColor(245, 245, 245));
    painter.drawEllipse(QRectF(x, rect.top() + 2, knob, knob));
}

} // namespace Style

} // namespace GameOverlay
