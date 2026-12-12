#include "balloon.h"

#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QPainterPath>
#include <QPointF>
#include <QStringList>
#include <QVector>

#include <cmath>

namespace {

  QFont comicFont(bool italic = false) {
    // Original: ID_COMIC_FONT_NAME = "Comic Sans MS",
    // IDS_DFLT_COMICSPNTSIZE = 12, IDS_COMICS_BOLD_DFLT = 700
    // (chat.rc / InitializeComicsFonts); whisper is the same LOGFONT with
    // lfItalic set (fonts.cpp SetFonts).
    // The bundled ComicSansMS.ttf is Regular only, so exactMatch() is
    // false for the bold/italic request -- do NOT fall back on that:
    // Qt/fontconfig synthesizes bold and oblique from the Regular face,
    // which is what the original got from GDI. Only fall back if the
    // family is absent entirely (bundled font failed to load).
    QString family = QStringLiteral("Comic Sans MS");
    if (!QFontDatabase::families().contains(family))
      family = QStringLiteral("DejaVu Sans");
    QFont f(family, 12, QFont::Bold);
    f.setItalic(italic);
    return f;
  }

  // The original's balloon geometry is in twips (balloon.cpp #defines),
  // device-fixed like the 12pt font: XBORDER=100, YBORDER=40,
  // TOPBORDER=-20, wave height 70 / interval 300, pen 28, nimbus 100.
  // At 96dpi, px = twips/15.
  int balloonPadX(const QFontMetrics &) { return 7; }
  int balloonPadY(const QFontMetrics &) { return 3; }
  int balloonTopPad(const QFontMetrics &) { return 3; }
  qreal balloonWaveAmp(const QFontMetrics &) { return 4.7; }
  qreal balloonWaveLen(const QFontMetrics &) { return 20.0; }
  qreal balloonPenW(const QFontMetrics &) { return 1.9; }
  // Waves (70) fit inside XBORDER (100); only the pen needs extra room.
  int balloonOver(const QFontMetrics &) { return 2; }
  // m_lineHeight = tmHeight + leading, leading = -40*reduction for Comic
  // Sans (fonts.cpp): lines are packed tighter than the font height.
  int balloonLineH(const QFontMetrics &fm) {
    return qMax(1, qRound(fm.height() * 0.85));
  }

  // Greedy word wrap using the same metric that drawing uses.
  QStringList wrapText(const QFontMetrics &fm, const QString &text,
                       int maxWidth) {
    QStringList out;
    const QStringList paragraphs = text.split(QLatin1Char('\n'));
    for (const QString &para : paragraphs) {
      const QStringList words =
          para.split(QLatin1Char(' '), Qt::SkipEmptyParts);
      if (words.isEmpty()) {
        out.append(QString());
        continue;
      }
      QString cur;
      for (QString w : words) {
        while (maxWidth > 1 && fm.horizontalAdvance(w) > maxWidth) {
          if (!cur.isEmpty()) {
            out.append(cur);
            cur.clear();
          }
          int lo = 1, hi = w.size();
          while (lo < hi) {
            const int mid = (lo + hi + 1) / 2;
            if (fm.horizontalAdvance(w.left(mid)) <= maxWidth)
              lo = mid;
            else
              hi = mid - 1;
          }
          out.append(w.left(lo));
          w = w.mid(lo);
        }
        const QString cand = cur.isEmpty() ? w : cur + QLatin1Char(' ') + w;
        if (cur.isEmpty() || fm.horizontalAdvance(cand) <= maxWidth)
          cur = cand;
        else {
          out.append(cur);
          cur = w;
        }
      }
      if (!cur.isEmpty())
        out.append(cur);
    }
    if (out.isEmpty())
      out.append(QString());
    return out;
  }

  // Sprinkle points that make an edge undulate; the caller smooths them into
  // the wavy border. Mirrors AddWavies() in the original client, where the
  // balloon outline was a single beta-spline with the tail inserted into it.
  void addWavies(QVector<QPointF> &pts, const QPointF &a, const QPointF &b,
                 qreal amp, qreal interval) {
    const qreal dist = std::hypot(b.x() - a.x(), b.y() - a.y());
    if (dist < 1.0 || amp <= 0.0 || interval <= 1.0 || dist / interval < 2.0)
      return; // original AddWavies appends nothing; caller adds the corner
    const int iWaves = int(dist / interval);
    const qreal waveLen = dist / iWaves;
    const QPointF unit((b.x() - a.x()) / dist, (b.y() - a.y()) / dist);
    const QPointF inc = unit * waveLen;
    // The original's normal was (unit.y, -unit.x), but its y axis points up.
    // Qt's points down, so flip the normal to keep the wavies bulging
    // *outward*.
    const QPointF extra(-unit.y() * amp, unit.x() * amp);
    QPointF base = a;
    for (int i = 0; i < iWaves - 1; ++i) {
      base += inc;
      pts.append((i & 1) ? base : base + extra);
    }
  }

  // Port of CBeta (tension = 5.0, bias = 1.0) from the original spline.cpp. The
  // old balloon outline is a *closed beta-spline*, which approximates its
  // control points: it rounds off the corners and the wave tips instead of
  // running through them the way Catmull-Rom does. Using the same matrix is
  // what makes the bubble read as the soft Comic Chat cloud.
  QPainterPath betaSpline(const QVector<QPointF> &cps, bool closed = true) {
    QPainterPath path;
    const int n = cps.size();
    if (n < 3)
      return path;

    const double tension = 5.0, bias = 1.0;
    const double b2 = bias * bias, b3 = bias * b2;
    const double d = 1.0 / (tension + 2.0 * b3 + 4.0 * (b2 + bias) + 2.0);
    double m[4][4];
    m[0][0] = -2.0 * b3;
    m[0][1] = 2.0 * (tension + b3 + b2 + bias);
    m[0][2] = -2.0 * (tension + b2 + bias + 1.0);
    m[0][3] = 2.0;
    m[1][0] = 6.0 * b3;
    m[1][1] = -3.0 * (tension + 2.0 * (b3 + b2));
    m[1][2] = 3.0 * (tension + 2.0 * b2);
    m[1][3] = 0.0;
    m[2][0] = -6.0 * b3;
    m[2][1] = 6.0 * (b3 - bias);
    m[2][2] = 6.0 * bias;
    m[2][3] = 0.0;
    m[3][0] = 2.0 * b3;
    m[3][1] = tension + 4.0 * (b2 + bias);
    m[3][2] = 2.0;
    m[3][3] = 0.0;
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 4; ++j)
        m[i][j] *= d;

    // GetKnot() (CSpline::GetKnot in the original). Open splines (after
    // BreakSpline cuts the tail gap) duplicate end knots, GetDups()=3.
    auto knot = [&](int index) -> QPointF {
      if (closed) {
        if (index == 0)
          return cps[n - 1];
        if (index == n + 1)
          return cps[0];
        if (index == n + 2)
          return cps[1];
        return cps[index - 1];
      }
      if (index < 3)
        return cps[0];
      if (index >= n + 1)
        return cps[n - 1];
      return cps[index - 2];
    };
    auto row = [&](int r, const QPointF &k0, const QPointF &k1,
                   const QPointF &k2, const QPointF &k3) -> QPointF {
      return QPointF(qRound(m[r][0] * k0.x() + m[r][1] * k1.x() +
                            m[r][2] * k2.x() + m[r][3] * k3.x()),
                     qRound(m[r][0] * k0.y() + m[r][1] * k1.y() +
                            m[r][2] * k2.y() + m[r][3] * k3.y()));
    };

    const int nKnots = closed ? n + 3 : n + 4; // CBeta::KnotCount()
    QPointF k0 = knot(0), k1 = knot(1), k2 = knot(2), k3 = knot(3);
    for (int i = 0;; ++i) {
      const QPointF c0 = row(3, k0, k1, k2, k3);
      const QPointF c1 = row(2, k0, k1, k2, k3);
      const QPointF c2 = row(1, k0, k1, k2, k3);
      const QPointF c3 = row(0, k0, k1, k2, k3);
      const QPointF b1 = c0 + c1 / 3.0;
      const QPointF b2 = b1 + (c1 + c2) / 3.0;
      const QPointF b3 = c0 + c1 + c2 + c3;
      if (i == 0)
        path.moveTo(c0);
      path.cubicTo(b1, b2, b3);
      if (i + 4 == nKnots)
        break;
      k0 = k1;
      k1 = k2;
      k2 = k3;
      k3 = knot(i + 4);
    }
    path.closeSubpath();
    return path;
  }

  // A run of consecutive text lines whose edge x stays (roughly) put.
  struct HRun {
    int x;
    int start;
    int end;
  };

  // Port of GetFilters(): merge line edges into runs so the outline steps only
  // on dramatic indents instead of jittering on every line.
  QVector<HRun> makeRuns(const QVector<int> &edge, bool left, int) {
    // GetFilters(): THRESH1=-70, THRESH2=70 twips = 4.67px at 96dpi.
    const int t1 = -5;
    const int t2 = 5;
    QVector<HRun> runs;
    runs.append({edge[0], 0, 0});
    for (int i = 1; i < edge.size(); ++i) {
      const int cur = runs.last().x;
      const int delta = edge[i] - cur;
      if (left) {
        if (delta <= t1) {
          runs.last().end = i - 1;
          runs.append({edge[i], i, i});
        } else if (delta <= 0) {
          runs.last().x = edge[i];
        } else if (delta >= t2) {
          const int next = (i + 1 < edge.size()) ? edge[i + 1] : edge[i];
          if (next - runs.last().x >= t2) {
            runs.last().end = i - 1;
            runs.append({qMin(edge[i], next), i, i});
          }
        }
      } else {
        if (delta >= -t1) {
          runs.last().end = i - 1;
          runs.append({edge[i], i, i});
        } else if (delta >= 0) {
          runs.last().x = edge[i];
        } else if (delta <= -t2) {
          const int next = (i + 1 < edge.size()) ? edge[i + 1] : edge[i];
          if (next - runs.last().x <= -t2) {
            runs.last().end = i - 1;
            runs.append({qMax(edge[i], next), i, i});
          }
        }
      }
    }
    runs.last().end = edge.size() - 1;
    return runs;
  }

} // namespace

void Balloon::build(const QRect &box) {
  const bool italic = (kind == BalloonKind::Whisper);
  const QFontMetrics fm(comicFont(italic));
  const int lineH = balloonLineH(fm);
  const int padX = balloonPadX(fm);
  const int padY = balloonPadY(fm);
  const int topPad = balloonTopPad(fm);
  const int over = balloonOver(fm);

  const QString up = text.toUpper();
  const int maxTextW = qMax(16, box.width() - 2 * padX - 2 * over);
  const int tw = qMin(qMax(16, fm.horizontalAdvance(up)), maxTextW);
  QStringList all = wrapText(fm, up, tw);

  const int maxTextH = qMax(lineH, box.height() - 2 * over - topPad - padY);
  const int maxLines = qMax(1, maxTextH / lineH);
  if (all.size() > maxLines) {
    const QStringList restLines = all.mid(maxLines);
    all = all.mid(0, maxLines);
    all.last() += QStringLiteral("...");
    rest = QStringLiteral("...") + restLines.join(QLatin1Char(' '));
  } else {
    rest.clear();
  }

  m_lines = all;
  m_lineRects.clear();
  const bool leftJustify = (kind == BalloonKind::Action);
  for (int i = 0; i < all.size(); ++i) {
    const int lw = qMin(tw, fm.horizontalAdvance(all[i]));
    const int lx = leftJustify ? 0 : (tw - lw) / 2;
    m_lineRects.append(
        QRect(over + padX + lx, over + topPad + i * lineH, lw, lineH));
  }
  displayText = all.join(QLatin1Char('\n'));
}

QSize Balloon::measure(const QRect &freeRect) const {
  const bool italic = (kind == BalloonKind::Whisper);
  const QFontMetrics fm(comicFont(italic));
  const int lineH = balloonLineH(fm);
  const int padX = balloonPadX(fm);
  const int padY = balloonPadY(fm);
  const int topPad = balloonTopPad(fm);
  const int over = balloonOver(fm);

  const QString up = text.toUpper();
  const int maxTextW = qMax(16, freeRect.width() - 2 * padX - 2 * over);
  const int tw = qMin(qMax(16, fm.horizontalAdvance(up)), maxTextW);
  QStringList all = wrapText(fm, up, tw);

  const int maxTextH =
      qMax(lineH, freeRect.height() - 2 * over - topPad - padY);
  const int maxLines = qMax(1, maxTextH / lineH);
  if (all.size() > maxLines)
    all = all.mid(0, maxLines);

  int maxLineW = 0;
  for (const QString &l : all)
    maxLineW = qMax(maxLineW, fm.horizontalAdvance(l));
  const int textW = qMax(16, maxLineW); // cloud hugs the widest line
  const int outerW = textW + 2 * padX + 2 * over;
  const int outerH = all.size() * lineH + topPad + padY + 2 * over;
  return QSize(qMin(freeRect.width(), outerW), qMin(freeRect.height(), outerH));
}

int Balloon::textLengthPx() const {
  const QFontMetrics fm(comicFont(kind == BalloonKind::Whisper));
  return fm.horizontalAdvance(text.toUpper());
}

int Balloon::lineHeightPx() const {
  const QFontMetrics fm(comicFont(kind == BalloonKind::Whisper));
  return balloonLineH(fm);
}

int Balloon::widestWordPx() const {
  const QFontMetrics fm(comicFont(kind == BalloonKind::Whisper));
  int widest = 0;
  for (const QString &w :
       text.toUpper().split(QLatin1Char(' '), Qt::SkipEmptyParts))
    widest = qMax(widest, fm.horizontalAdvance(w));
  return widest;
}

void Balloon::layout(const QRect &slot, const QRect &spriteRect,
                     const QPoint &facePt) {
  sprite = spriteRect;
  faceP = facePt.isNull()
              ? QPoint(sprite.center().x(), sprite.top() + sprite.height() / 4)
              : facePt;

  // Panel layout already chose x (overlapping the speaker's arrowX, or the
  // free-rect left edge for action boxes); keep it.
  const QSize s = measure(slot);
  rect = QRect(slot.left(), slot.top(), s.width(), s.height());
  build(rect);
}

qreal Balloon::tailBreakX() const {
  // AddArrow(): xbreak clamped to the bottom line span (SMALLDELTA=150
  // twips), then the 45-degree clamp moves xbreak toward the tip.
  const int n = m_lineRects.size();
  if (n == 0)
    return rect.center().x();
  constexpr qreal tw = 1.0 / 15.0;
  const int lineH = balloonLineH(QFontMetrics(comicFont(kind == BalloonKind::Whisper)));
  const qreal bottomY = rect.top() + m_lineRects[0].top() + n * lineH + 60 * tw;
  qreal xb = qBound(rect.left() + m_lineRects[n - 1].left() + 150 * tw,
                    qreal(faceP.x()),
                    rect.left() + m_lineRects[n - 1].right() + 1 - 150 * tw);
  qreal tipY = sprite.top() - 200 * tw;
  if (tipY - bottomY < 100 * tw)
    tipY = bottomY + 100 * tw;
  const qreal dy = tipY - bottomY;
  if (std::abs(faceP.x() - xb) > dy)
    xb = faceP.x() - (faceP.x() > xb ? dy : -dy);
  return xb;
}

bool Balloon::fitText(const QRect &box) {
  build(box);
  return !rest.isEmpty();
}

void Balloon::paint(QPainter *p) const {
  p->save();

  const bool isAction = kind == BalloonKind::Action;
  const bool isThink = kind == BalloonKind::Think;
  const bool isWhisper = kind == BalloonKind::Whisper;

  p->setFont(comicFont(isWhisper));
  const QFontMetrics fm(comicFont(isWhisper));
  const int lineH = balloonLineH(fm);
  const int n = qMin(m_lines.size(), m_lineRects.size());

  // Original geometry is in twips (MM_TWIPS, balloon.cpp #defines);
  // px = twips/15 at 96dpi, device-fixed like the 12pt font.
  constexpr qreal tw = 1.0 / 15.0;
  const qreal penW = 28 * tw;        // m_pen
  const qreal xBorder = 100 * tw;    // XBORDER
  const qreal yBorder = 40 * tw;     // YBORDER
  const qreal topBorder = -20 * tw;  // TOPBORDER
  const qreal baseAdd = 40 * tw;     // 30 * (240/180), fonts.cpp
  const qreal waveH = 70 * tw;       // HWAVEHEIGHT/VWAVEHEIGHT
  const qreal waveInterval = 300 * tw;

  const QColor fill = Qt::white; // original always fills white, whisper too

  if (n > 0 && isAction) {
    // CBWoodringBox: plain rectangle XBOXDELTA/YBOXDELTA around text bbox.
    qreal l = 1e9, r = -1e9;
    for (int i = 0; i < n; ++i) {
      l = qMin(l, qreal(rect.left() + m_lineRects[i].left()));
      r = qMax(r, qreal(rect.left() + m_lineRects[i].right() + 1));
    }
    const qreal top = rect.top() + m_lineRects[0].top() - 50 * tw;
    const qreal bottom = rect.top() + m_lineRects[n - 1].top() + lineH + 50 * tw;
    p->setPen(QPen(Qt::black, penW, Qt::SolidLine, Qt::RoundCap,
                   Qt::RoundJoin));
    p->setBrush(fill);
    p->drawRect(QRectF(l - 90 * tw, top, (r - l) + 180 * tw, bottom - top));
  } else if (n > 0) {
    // Faithful port of CreateBalloonSpline() + GetFilters() +
    // PermuteFilters() (balloon.cpp:466-545, 1700-1735): control points
    // are the corners of the tightly-binding ragged text box, offset by
    // XBORDER/YBORDER with the PermuteFilters y adjustments, wavies
    // (70/300 twips) sprinkled along long edges, closed CBeta spline
    // (tension 5, bias 1, spline.cpp:65).
    QVector<int> lineLeft(n), lineRight(n);
    for (int i = 0; i < n; ++i) {
      lineLeft[i] = rect.left() + m_lineRects[i].left();
      lineRight[i] = rect.left() + m_lineRects[i].right() + 1;
    }
    const qreal top0 = rect.top() + m_lineRects[0].top();
    auto lineY = [&](int i) { return top0 + i * lineH; };

    struct Filter {
      int start, end;
      qreal x, y;
    };
    auto filters = [&](bool left) {
      const QVector<HRun> runs =
          makeRuns(left ? lineLeft : lineRight, left, lineH);
      QVector<Filter> out;
      qreal lastX = left ? 1e9 : -1e9;
      for (int i = 0; i < runs.size(); ++i) {
        Filter f{runs[i].start, runs[i].end,
                 runs[i].x + (left ? -xBorder : xBorder), 0};
        if (i == 0)
          f.y = lineY(0) - (topBorder + yBorder); // +m_topOffset (0)
        else if (left ? (f.x < lastX) : (f.x > lastX))
          f.y = lineY(f.start) - yBorder; // extends outward
        else
          f.y = lineY(f.start) + yBorder + baseAdd; // indents
        lastX = f.x;
        out.append(f);
      }
      return out;
    };
    const QVector<Filter> lf = filters(true);
    const QVector<Filter> rf = filters(false);
    const qreal finalY = lineY(n) + 60 * tw; // PermuteFilters return

    QVector<QPointF> pts;
    auto addPt = [&](const QPointF &pt) {
      if (!pts.isEmpty() && (pt - pts.last()).manhattanLength() < 0.01)
        return;
      pts.append(pt);
    };
    // Left filters, top to bottom.
    for (int i = 0; i < lf.size(); ++i) {
      const QPointF thisPt(lf[i].x, lf[i].y);
      if (i > 0)
        addWavies(pts, pts.last(), thisPt, waveH, waveInterval);
      addPt(thisPt);
      const QPointF nextPt(lf[i].x,
                           i == lf.size() - 1 ? finalY : lf[i + 1].y);
      addWavies(pts, pts.last(), nextPt, waveH, waveInterval);
      addPt(nextPt);
    }
    // Right filters, bottom to top.
    qreal lastY = finalY;
    for (int i = rf.size() - 1; i >= 0; --i) {
      const QPointF thisPt(rf[i].x, lastY);
      addWavies(pts, pts.last(), thisPt, waveH, waveInterval);
      addPt(thisPt);
      const QPointF nextPt(rf[i].x, rf[i].y);
      lastY = rf[i].y;
      addWavies(pts, pts.last(), nextPt, waveH, waveInterval);
      addPt(nextPt);
    }
    addWavies(pts, pts.last(), pts.first(), waveH, waveInterval);

    const bool wantTail = !isThink && !sprite.isNull() && sprite.width() > 0;
    QPainterPath path;
    if (!wantTail) {
      path = betaSpline(pts, true);
    } else {
      // AddArrow() + BreakSpline(): gap of 2*80 twips cut into the bottom
      // edge at xbreak (clamped to the bottom line span, SMALLDELTA=150),
      // tip at (arrowX, bodyTop+200), 45-degree clamp by moving xbreak,
      // MINTAILHEIGHT=100. Tail sides are CArc segments, altitude 5% of
      // tail length (balloon.cpp:1513-1535, traj.cpp CArc).
      const qreal xb = tailBreakX();
      const qreal bottomY = finalY;
      qreal tipY = sprite.top() - 200 * tw;
      if (tipY - bottomY < 100 * tw)
        tipY = bottomY + 100 * tw;
      const qreal halfGap = 80 * tw;
      const QPointF gapL(xb - halfGap, bottomY), gapR(xb + halfGap, bottomY);
      const QPointF tip(faceP.x(), tipY);

      // Cut the gap into the bottom edge and insert the tip (repeated so
      // the approximating beta spline comes to a point at the tip and
      // smooths the lips into the bottom outline, as BreakSpline's
      // closest-point lips do in the original).
      QVector<QPointF> cut;
      for (const QPointF &pt : pts) {
        if (std::abs(pt.y() - bottomY) < 0.01 && pt.x() > gapL.x() &&
            pt.x() < gapR.x())
          continue;
        cut.append(pt);
      }
      int insertAt = cut.size();
      for (int i = 0; i < cut.size(); ++i)
        if (std::abs(cut[i].y() - bottomY) < 0.01 && cut[i].x() >= gapR.x()) {
          insertAt = i;
          break;
        }
      cut.insert(insertAt, gapR);
      cut.insert(insertAt, tip);
      cut.insert(insertAt, tip);
      cut.insert(insertAt, tip);
      cut.insert(insertAt, gapL);
      path = betaSpline(cut, true);
    }

    if (isWhisper) {
      // Nimbus pen 100 twips white, then dashed pen: dashArray {100,100}.
      p->setPen(QPen(Qt::white, 100 * tw, Qt::SolidLine, Qt::RoundCap,
                     Qt::RoundJoin));
      p->setBrush(fill);
      p->drawPath(path);
      QPen dash(Qt::black, penW, Qt::CustomDashLine, Qt::RoundCap,
                Qt::RoundJoin);
      dash.setDashPattern({100 * tw / penW, 100 * tw / penW});
      p->setPen(dash);
      p->setBrush(Qt::NoBrush);
      p->drawPath(path);
    } else {
      p->setPen(QPen(Qt::black, penW, Qt::SolidLine, Qt::RoundCap,
                     Qt::RoundJoin));
      p->setBrush(fill);
      p->drawPath(path);
    }
  }

  if (isThink && !sprite.isNull()) {
    // CBWoodringThink::Draw(): bubbles from (arrowX, body top + 200) up to
    // the cloud bottom, BUBBLEHEIGHT=150, INTERBUBBLE=100, widening toward
    // ENDBUBBLEWIDTH=400 at the cloud end.
    const qreal bubbleH = 150 * tw;
    const QPointF tail(faceP.x(), sprite.top() - 200 * tw);
    const QPointF entry(rect.center().x(), rect.bottom() - 1);
    const qreal deltaY = tail.y() - entry.y();
    if (deltaY > 0) {
      const int nBubbles = int((deltaY + 100 * tw) / (bubbleH + 100 * tw));
      if (nBubbles > 0) {
        const qreal spacing =
            nBubbles > 1 ? (deltaY - bubbleH * nBubbles) / (nBubbles - 1) : 0;
        QPointF delta = entry - tail;
        const qreal len = std::hypot(delta.x(), delta.y());
        const QPointF norm = len > 0 ? delta / len : QPointF(0, -1);
        QPointF start = tail + norm * (bubbleH / 2);
        const QPointF increment = norm * (bubbleH + spacing);
        const qreal widthDelta =
            nBubbles > 1 ? (400 * tw - bubbleH) / (2 * (nBubbles - 1)) : 0;
        qreal widthAdj = 0;
        p->setPen(QPen(Qt::black, penW));
        p->setBrush(Qt::white);
        for (int i = 0; i < nBubbles; ++i) {
          p->drawEllipse(start, bubbleH / 2 + widthAdj, bubbleH / 2);
          start += increment;
          widthAdj += widthDelta;
        }
      }
    }
  }

  // Draw the laid-out lines exactly where the outline was built around them.
  p->setPen(Qt::black);
  const int hAlign = isAction ? int(Qt::AlignLeft) : int(Qt::AlignHCenter);
  for (int i = 0; i < m_lines.size() && i < m_lineRects.size(); ++i) {
    const QRect lr = m_lineRects[i].translated(rect.topLeft());
    p->drawText(lr, hAlign | Qt::AlignTop, m_lines[i]);
  }
  p->restore();
}
