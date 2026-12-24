/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_PAGESCROLL_H
#define MADRIP_GUI_PAGESCROLL_H

#include <QEvent>
#include <QScrollArea>
#include <QScrollBar>

/* A page that scrolls up and down only, and so asks for the width of what
 * is in it: a language with longer words widens the window, where it would
 * be cut off at the side.  Asked again as what is in it changes: Qt shows a
 * new widget's children only after it is built, and until then they have
 * no size. */
class PageScroll : public QScrollArea {
  public:
    PageScroll()
    {
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setWidgetResizable(true);
        setFrameShape(QFrame::NoFrame);
    }

    QSize minimumSizeHint() const override
    {
        QSize size = QScrollArea::minimumSizeHint();
        if (widget())
            size.setWidth(widget()->minimumSizeHint().width() +
                          verticalScrollBar()->sizeHint().width());
        return size;
    }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == widget() && event->type() == QEvent::LayoutRequest)
            updateGeometry();
        return QScrollArea::eventFilter(watched, event);
    }
};

#endif
