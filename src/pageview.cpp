#include "pageview.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QSettings>
#include <QtMath>

PageView::PageView(QWidget *parent) : QWidget(parent) {
  setBackgroundRole(QPalette::Base);
  setAutoFillBackground(true);
  setMinimumSize(400, 300);
}

namespace {
// Original constants (twips, 15 twips/px at 96dpi): COMFORTABLEPANELWIDTH
// 3000 (pageview.cpp), MINUNITPANELWIDTH 2300 (panel.h), interstice 144
// (panel.cpp), SCROLLWIDTH 16px, DEFAULTPANELPERCOLUMN 3 (defines.h).
constexpr int kComfortablePx = 3000 / 15; // 200
constexpr int kMinPanelPx = 2300 / 15;    // 153
constexpr int kScrollPx = 16;
} // namespace

int PageView::prospectivePanelWidth(int nWide, int viewportWidth,
                                    int viewportHeight) const {
  // Port of CPageView::GetProspectivePanelWidth.
  const int xWidth = viewportWidth - kScrollPx;
  int goal = (xWidth + m_gap * (1 - nWide)) / nWide;
  if (viewportHeight > 0 && goal > 0) {
    // Reduce so an integral number of panels fit height-wise.
    const int nHigh =
        qMax(1, qCeil(double(viewportHeight + m_gap) / (goal + m_gap)));
    const int goalHeight = (viewportHeight + m_gap * (1 - nHigh)) / nHigh;
    goal = qMin(goal, goalHeight);
  }
  return goal;
}

int PageView::fitPanelsWide(int viewportWidth, int viewportHeight) const {
  // Port of CPageView::FitPanelsWide: largest count 1..5 whose prospective
  // panel width stays comfortable; typically 3-4 at normal window widths.
  int best = 1;
  for (int n = 1; n <= 5; ++n) {
    if (prospectivePanelWidth(n, viewportWidth, viewportHeight) >=
        kComfortablePx)
      best = n;
    else
      break;
  }
  return best;
}

QSize PageView::computeCell(int viewportWidth) const {
  const int viewportHeight =
      parentWidget() ? parentWidget()->height() : 0;
  const int cols = fitPanelsWide(viewportWidth, viewportHeight);
  if (cols != m_columns) {
    m_columns = cols;
    // Persist like the original UnitsWide registry value.
    QSettings s(QStringLiteral("ComicChatNG"), QStringLiteral("ComicChatNG"));
    s.setValue(QStringLiteral("UnitsWide"), cols);
  }
  const int cellW = qMax(
      kMinPanelPx,
      prospectivePanelWidth(cols, viewportWidth, viewportHeight));
  return QSize(cellW, cellW); // square: SetPanelsWide sets height = width
}

QSize PageView::targetCell() const {
  return computeCell(parentWidget() ? parentWidget()->width() : 1200);
}

void PageView::reflowForWidth(int viewportWidth) {
  const QSize cell = computeCell(viewportWidth);
  if (cell == m_cell)
    return relayout();
  m_cell = cell;
  // Uniform grid: re-layout every existing panel at the new size. Like
  // the original's history reload on SetPanelsWide, a panel whose
  // balloons no longer fit clear of each other at the new size is split
  // into multiple frames -- never rendered with overlapping balloons.
  QVector<ComicPanel> rebuilt;
  for (const ComicPanel &panel : m_panels) {
    QVector<Balloon> pending = panel.balloons;
    if (pending.isEmpty()) {
      ComicPanel copy = panel;
      copy.size = m_cell;
      copy.establishing = rebuilt.isEmpty();
      copy.layout();
      rebuilt.append(copy);
      continue;
    }
    while (!pending.isEmpty()) {
      ComicPanel sub;
      sub.backdrop = panel.backdrop;
      sub.size = m_cell;
      sub.establishing = rebuilt.isEmpty();
      int taken = 0;
      for (const Balloon &b : pending) {
        ComicPanel trial = sub;
        trial.balloons.append(b);
        // Only speakers (plus their talk-tos) are in frame.
        for (const PanelCharacter &ch : panel.characters) {
          bool keep = false;
          for (const Balloon &tb : trial.balloons)
            keep = keep || ch.nick.compare(tb.speaker, Qt::CaseInsensitive) == 0;
          if (!keep)
            for (const PanelCharacter &sp : panel.characters)
              keep = keep || (!sp.talkTo.isEmpty() &&
                              ch.nick.compare(sp.talkTo, Qt::CaseInsensitive) == 0 &&
                              trial.containsSpeaker(sp.nick));
          if (keep && !trial.containsSpeaker(ch.nick))
            trial.characters.append(ch);
        }
        trial.layout();
        if (!trial.fits && taken > 0)
          break;
        sub = trial;
        ++taken;
        if (!trial.fits)
          break; // lone balloon force-fit/split; leftovers handled below
      }
      rebuilt.append(sub);
      pending = pending.mid(taken);
      // Overflow text from a force-fit lone balloon becomes its own frame.
      for (const BalloonContinuation &c : sub.leftovers) {
        Balloon cont;
        cont.kind = c.kind;
        cont.speaker = c.speaker;
        cont.text = c.text;
        pending.prepend(cont);
      }
    }
  }
  m_panels = rebuilt;
  m_rendered.clear();
  for (const ComicPanel &panel : m_panels)
    m_rendered.append(panel.render());
  if (m_hasTitle)
    renderTitle();
  relayout();
}

void PageView::clear() {
  m_panels.clear();
  m_rendered.clear();
  relayout();
}

void PageView::setTitle(const QString &title, const QVector<TitleStar> &stars) {
  m_title = title;
  m_stars = stars;
  m_hasTitle = !m_title.isEmpty() || !m_stars.isEmpty();
  if (m_cell.isEmpty())
    computeCell(parentWidget() ? parentWidget()->width() : 1200);
  renderTitle();
  relayout();
}

void PageView::renderTitle() {
  if (!m_hasTitle) {
    m_titleImage = QImage();
    return;
  }
  if (m_cell.isEmpty() || m_cell.width() < 80 || m_cell.height() < 60) {
    m_titleImage = QImage();
    return;
  }

  QImage img(m_cell, QImage::Format_ARGB32);
  img.fill(Qt::white);
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  const int W = m_cell.width();
  const int H = m_cell.height();
  int y = qRound(H * 0.05);

  // Title caption, wrapped (never elided) so "SIGHTED IN CYBERSPACE" and the
  // other long captions break onto a second line like the original.
  if (!m_title.isEmpty()) {
    QFont titleFont(QStringLiteral("Comic Sans MS"));
    titleFont.setBold(true);
    titleFont.setPixelSize(qBound(10, W / 13, 26));
    p.setFont(titleFont);
    p.setPen(Qt::black);
    const QFontMetrics tfm(titleFont);
    const int titleW = W - 16;
    const QRect wrapped = tfm.boundingRect(
        QRect(0, 0, titleW, H),
        Qt::TextWordWrap | Qt::AlignHCenter | Qt::AlignTop, m_title);
    const QRect titleRect(8, y, titleW, wrapped.height());
    p.drawText(titleRect, Qt::TextWordWrap | Qt::AlignHCenter | Qt::AlignTop,
               m_title);
    y = titleRect.bottom() + 3;
  }

  // "STARRING" caption.
  QFont starFont(QStringLiteral("Comic Sans MS"));
  starFont.setBold(true);
  starFont.setPixelSize(qBound(8, W / 30, 16));
  p.setFont(starFont);
  const QFontMetrics sfm(starFont);
  const QRect starRect(8, y, W - 16, sfm.height());
  p.drawText(starRect, Qt::AlignHCenter | Qt::AlignTop,
             QStringLiteral("STARRING"));
  y = starRect.bottom() + 3;

  // Star rows: one fixed icon column and one fixed name column, so every
  // avatar and every name lines up; the block is centred as a whole.
  const int rowH = qMax(14, H / 9);
  const int iconSize = qBound(12, rowH - 4, 34);
  const int iconGap = 6;
  QFont nickFont(QStringLiteral("Comic Sans MS"));
  nickFont.setBold(true);
  nickFont.setPixelSize(qBound(7, W / 34, 13));
  p.setFont(nickFont);
  const QFontMetrics nfm(nickFont);

  int maxNameW = 0;
  for (const TitleStar &star : m_stars)
    maxNameW = qMax(maxNameW, nfm.horizontalAdvance(star.nick));
  maxNameW = qMin(maxNameW, W / 2);
  const int x0 = qMax(6, (W - (iconSize + iconGap + maxNameW)) / 2);

  for (const TitleStar &star : m_stars) {
    if (y + rowH > H - 4)
      break;
    const QRect iconBox(x0, y + (rowH - iconSize) / 2, iconSize, iconSize);
    if (!star.icon.isNull()) {
      const QImage icon = star.icon.scaled(iconBox.size(), Qt::KeepAspectRatio,
                                           Qt::SmoothTransformation);
      const QRect dst(iconBox.center().x() - icon.width() / 2,
                      iconBox.center().y() - icon.height() / 2, icon.width(),
                      icon.height());
      p.drawImage(dst, icon);
    }
    p.setPen(Qt::black);
    const QRect nickRect(x0 + iconSize + iconGap, y, maxNameW, rowH);
    p.drawText(nickRect, Qt::AlignLeft | Qt::AlignVCenter,
               nfm.elidedText(star.nick, Qt::ElideRight, nickRect.width()));
    y += rowH;
  }

  p.end();
  m_titleImage = img;
}

void PageView::addPanel(const ComicPanel &panel) {
  reflowForWidth(parentWidget() ? parentWidget()->width() : 1200);

  ComicPanel copy = panel;
  copy.size = m_cell;
  // Establishing(): first panel(s) don't zoom bodies in.
  copy.establishing = m_panels.isEmpty();
  copy.layout();
  m_panels.append(copy);
  m_rendered.append(copy.render());
  relayout();
}

void PageView::replaceLastPanel(const ComicPanel &panel) {
  if (m_panels.isEmpty()) {
    addPanel(panel);
    return;
  }
  ComicPanel copy = panel;
  copy.size = m_cell;
  copy.establishing = m_panels.size() <= 1;
  copy.layout();
  m_panels.last() = copy;
  m_rendered.last() = copy.render();
  relayout();
}

ComicPanel PageView::lastPanel() const {
  if (m_panels.isEmpty())
    return ComicPanel();
  return m_panels.last();
}

QSize PageView::sizeHint() const {
  const int cells = m_rendered.size() + (m_hasTitle ? 1 : 0);
  if (cells == 0)
    return QSize(640, 300);
  const QSize c = m_cell.isEmpty() ? targetCell() : m_cell;
  const int rows = (cells + m_columns - 1) / m_columns;
  return QSize(m_margin * 2 + m_columns * c.width() + (m_columns - 1) * m_gap,
               m_margin * 2 + rows * c.height() + (rows - 1) * m_gap);
}

void PageView::relayout() {
  // Size the widget to its content so the scroll area keeps real scroll bars.
  setFixedSize(sizeHint());
  update();
}

void PageView::paintEvent(QPaintEvent *) {
  QPainter p(this);
  // The comic page is white paper, like the original client.
  p.fillRect(rect(), QColor(255, 255, 255));

  if (m_rendered.isEmpty() && !m_hasTitle) {
    p.setPen(QColor(90, 90, 90));
    p.drawText(rect(), Qt::AlignCenter,
               tr("No comic panels yet — connect and say something."));
    return;
  }

  const int cw = m_cell.width();
  const int ch = m_cell.height();
  int cell = 0;
  if (m_hasTitle && !m_titleImage.isNull()) {
    p.drawImage(m_margin, m_margin, m_titleImage);
    ++cell;
  }
  for (int i = 0; i < m_rendered.size(); ++i, ++cell) {
    const int col = cell % m_columns;
    const int row = cell / m_columns;
    const int x = m_margin + col * (cw + m_gap);
    const int y = m_margin + row * (ch + m_gap);
    p.drawImage(x, y, m_rendered[i]);
  }
}