#include "panel.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <random>

// Port of the original panel layout (v2.5-beta-1-modern/panel.cpp):
//  - LayoutAvatars(): only speakers (plus talk-tos) are in the frame, ordered
//    and flipped by the greedy EvalPair() rating, every body scaled to the
//    same height (unitHeight/1.9, normHeight is a constant 100 in
//    avatar.cpp GetDimInfo), bottom-aligned on the panel floor, equal
//    margins between bodies and borders, zoomed in to fill the width when
//    they fit (unless this is an establishing panel).
//  - LayoutBalloons()/LayoutBalloon()/GetCloudEstimate()/
//    GetInterveningBBox(): balloons live in the top half of the panel, are
//    placed in speaking order, each with a randomized goal width and an x
//    that overlaps its speaker's arrowX, stacked below earlier balloons
//    they overlap. If a balloon cannot fit, layout fails and the caller
//    starts a new panel (AddLine), except a lone balloon, which is
//    force-fit and split (ForceFitBalloon).

namespace {

// Original logical units: panel is square, min 2300x2300 (panel.h
// MINUNITPANELWIDTH, pageview.cpp SetPanelsWide sets height = width).
constexpr double kUnit = 2300.0;

// EvalPair() rating for body b1 relative to b2, deltaPlacement = index
// difference (b2 - b1). flip=true means facing left (original m_flip).
int evalPair(const PanelCharacter &b1, const PanelCharacter &b2,
             int deltaPlacement) {
  int rating = 0;
  bool desiredDir;
  if (deltaPlacement > 0) {
    desiredDir = false; // b2 is to the right: face right (unflipped)
  } else {
    desiredDir = true;
    deltaPlacement = -deltaPlacement;
  }
  if (b1.talkTo.isEmpty()) {
    if (b1.flip != desiredDir)
      rating += 4;
    if (b2.flip == desiredDir)
      rating += 2;
  } else if (b1.talkTo.compare(b2.nick, Qt::CaseInsensitive) == 0) {
    if (b1.flip == desiredDir)
      rating += 4 * (deltaPlacement - 1);
    else
      rating += 40;
    if (b2.flip == desiredDir)
      rating += 4;
  }
  return rating;
}

// EvalPlacement(): try inserting rec at index with both flips, keep best.
int evalPlacement(QVector<PanelCharacter *> &placed, PanelCharacter *rec,
                  int index, bool &dir) {
  placed.insert(index, rec);
  int ratingR = 0, ratingL = 0;
  const int n = placed.size();
  for (int pass = 0; pass < 2; ++pass) {
    rec->flip = pass == 1;
    int &rating = pass == 0 ? ratingR : ratingL;
    for (int i = 0; i < n; ++i)
      for (int j = i + 1; j < n; ++j)
        rating += evalPair(*placed[i], *placed[j], j - i) +
                  evalPair(*placed[j], *placed[i], i - j);
  }
  placed.remove(index);
  if (ratingR < ratingL) {
    dir = false;
    return ratingR;
  }
  if (ratingR > ratingL) {
    dir = true;
    return ratingL;
  }
  dir = rec->flip; // tie: keep last direction (m_lastDir)
  return ratingR;
}

} // namespace

bool ComicPanel::containsSpeaker(const QString &nick) const {
  for (const PanelCharacter &ch : characters) {
    if (ch.nick.compare(nick, Qt::CaseInsensitive) == 0)
      return true;
  }
  return false;
}

bool ComicPanel::layout() {
  if (size.width() < 160)
    size = QSize(320, 320);
  leftovers.clear();
  fits = true;
  backdropZoom = 1.0;

  const int n = characters.size();
  if (n == 0)
    return true;

  // --- OrderAvatars()/DoGreedyOrdering(): insert each body at the position
  // (and flip) with the lowest EvalPair rating.
  QVector<PanelCharacter *> placed;
  for (int i = 0; i < n; ++i) {
    PanelCharacter *rec = &characters[i];
    int bestRating = 1000, bestPos = 0;
    bool bestDir = rec->flip;
    for (int j = 0; j <= placed.size(); ++j) {
      bool dir;
      const int rating = evalPlacement(placed, rec, j, dir);
      if (rating < bestRating) {
        bestRating = rating;
        bestPos = j;
        bestDir = dir;
      }
    }
    rec->flip = bestDir;
    placed.insert(bestPos, rec);
  }
  QVector<PanelCharacter> ordered;
  for (PanelCharacter *p : placed)
    ordered.append(*p);
  characters = ordered;

  // --- LayoutAvatars() scaling: maxBodyHeight = unitHeight/1.9; normHeight
  // is constant, so every body is drawn at exactly that height (width by
  // aspect), then shrunk to fit the width or zoomed in to fill it.
  const int W = size.width(), H = size.height();
  const int maxBodyHeight = int(H / 1.9);
  QVector<int> widths(n), heights(n), headHeights(n), tops(n);
  int bdyWidth = 0;
  for (int i = 0; i < n; ++i) {
    const QSize orig = characters[i].body.size();
    if (orig.isEmpty()) {
      widths[i] = heights[i] = headHeights[i] = 0;
      continue;
    }
    heights[i] = maxBodyHeight;
    tops[i] = H - maxBodyHeight; // top[i] = -unitHeight + height
    widths[i] = qRound(double(maxBodyHeight) / orig.height() * orig.width());
    // headHeight: simple avatars ydim/2 (avatar.cpp GetDimInfo); complex
    // approx. the same here since we only have the composited body.
    headHeights[i] = heights[i] / 2;
    bdyWidth += widths[i];
  }

  double zoomFactor = 1.0;
  if (bdyWidth > W) {
    const double reduction = double(W) / bdyWidth;
    bdyWidth = 0;
    for (int i = 0; i < n; ++i) {
      heights[i] = qRound(heights[i] * reduction);
      widths[i] = qRound(widths[i] * reduction);
      tops[i] = H - heights[i];
      headHeights[i] = qRound(headHeights[i] * reduction);
      bdyWidth += widths[i];
    }
  } else if (!establishing && bdyWidth > 0) {
    zoomFactor = double(W) / bdyWidth;
    int maxHead = 0;
    for (int h : headHeights)
      maxHead = qMax(maxHead, h);
    if (maxHead > 0) {
      // don't cut at neck: headFactor = maxBodyHeight/(maxHeadHeight*1.2)
      const double headFactor = double(maxBodyHeight) / (maxHead * 1.2);
      zoomFactor = qMin(zoomFactor, headFactor);
    }
    if (zoomFactor < 1.1)
      zoomFactor = 1.0;
    if (zoomFactor != 1.0) {
      bdyWidth = 0;
      for (int i = 0; i < n; ++i) {
        heights[i] = qRound(heights[i] * zoomFactor);
        widths[i] = qRound(widths[i] * zoomFactor);
        bdyWidth += widths[i];
      }
    }
  }
  backdropZoom = zoomFactor;

  const int margin = (W - bdyWidth) / (n + 1);
  int xOffset = margin;
  for (int i = 0; i < n; ++i) {
    PanelCharacter &ch = characters[i];
    if (ch.body.isNull() || widths[i] <= 0)
      continue;
    // Body top is fixed at H - maxBodyHeight. When zoomed in, the original
    // LayoutAvatars() does NOT recompute top[i] (panel.cpp zoom branch), so
    // the enlarged body overflows below the panel floor and is cropped
    // there -- heads never rise into the balloon band (top half). Shrinking
    // to fit width does recompute top, keeping bodies on the floor.
    ch.bodyRect = QRect(xOffset, tops[i], widths[i], heights[i]);
    ch.bodyScaled = ch.body.scaled(widths[i], heights[i],
                                   Qt::IgnoreAspectRatio,
                                   Qt::SmoothTransformation);
    const QSize orig = ch.body.size();
    const qreal fx = qreal(widths[i]) / orig.width();
    const qreal fy = qreal(heights[i]) / orig.height();
    if (ch.faceTip.x() >= 0 && ch.faceTip.y() >= 0) {
      int tipX = qRound(ch.faceTip.x() * fx);
      if (ch.flip)
        tipX = widths[i] - tipX; // GetDimInfo: faceX = xdim - faceX if flip
      ch.facePoint = QPoint(ch.bodyRect.left() + tipX,
                            ch.bodyRect.top() + qRound(ch.faceTip.y() * fy));
    } else {
      ch.facePoint = QPoint(ch.bodyRect.center().x(),
                            ch.bodyRect.top() + heights[i] / 4);
    }
    xOffset += widths[i] + margin;
  }

  // --- LayoutBalloons()
  const int nb = balloons.size();
  if (nb == 0)
    return true;

  // GetBalloonRect(): top half, inset by the border width (60 units).
  const int border = 4; // m_borderWidth=60 twips = 4px at 96dpi, device-fixed
  const QRect freeRect(border, border, W - 2 * border, H / 2 - border);
  const int minHook = 7; // MINHOOKHEIGHT = 100 twips

  // srand(m_seed): same panel always lays out the same random way.
  quint32 seed = 2166136261u;
  for (const Balloon &b : balloons)
    for (QChar c : b.speaker + b.text)
      seed = (seed ^ c.unicode()) * 16777619u;
  std::mt19937 rng(seed);
  auto randfloat = [&]() { return std::uniform_real_distribution<double>(0, 1)(rng); };

  // Painted cloud bounds: Balloon::paint's wavy outline bulges past the
  // layout rect (wave amp 4.7px from edge lines inset 2px, plus pen, plus
  // the whisper nimbus), so overlap checks must use the rect inflated by
  // this margin -- the original's GetCloudBBox() likewise returns the true
  // spline bbox (m_trueBox, balloon.cpp:1431 ComputeCloudBBox), and
  // GetInterveningBBox() docks new balloons below earlier cloud bboxes
  // (panel.cpp:167), never letting clouds intersect.
  constexpr int paintMargin = 6;
  auto cloudBox = [](const QRect &rect) {
    return rect.adjusted(-paintMargin, -paintMargin, paintMargin,
                         paintMargin);
  };
  // A placed balloon's tail as painted: two edges from the gap lips in the
  // cloud bottom to the tip (say/whisper), or the think bubble trail.
  struct Tail {
    QVector<QLineF> segs;
    qreal halfWidth = 0; // painted half-thickness around the segments
  };
  QVector<QRect> cloudBoxes; // painted bounds of placed balloons
  QVector<Tail> tails;

  auto segHitsRect = [](const QLineF &seg, const QRectF &rf) {
    if (rf.contains(seg.p1()) || rf.contains(seg.p2()))
      return true;
    const QLineF edges[4] = {
        QLineF(rf.topLeft(), rf.topRight()),
        QLineF(rf.topRight(), rf.bottomRight()),
        QLineF(rf.bottomRight(), rf.bottomLeft()),
        QLineF(rf.bottomLeft(), rf.topLeft())};
    for (const QLineF &e : edges) {
      QPointF hit;
      if (seg.intersects(e, &hit) == QLineF::BoundedIntersection)
        return true;
    }
    return false;
  };
  // Tail geometry as Balloon::paint draws it: gap lips (xb +/- 5.3px,
  // BreakSpline gapwidth 80 twips) in the cloud bottom near arrowX, tip
  // above the head, 45-degree clamp. Think: bubble trail from cloud
  // bottom center to above the head, bubbles up to 400 twips wide.
  auto tailFor = [&](const Balloon &bl, const QRect &rect, const QRect &spr,
                     const QPoint &fc) {
    Tail tail;
    if (bl.kind == BalloonKind::Action || spr.isNull())
      return tail;
    if (bl.kind == BalloonKind::Think) {
      tail.segs.append(QLineF(QPointF(rect.center().x(), rect.bottom()),
                              QPointF(fc.x(), spr.top() - 13)));
      tail.halfWidth = 14; // ENDBUBBLEWIDTH/2 = 200 twips
      return tail;
    }
    // Matches Balloon::paint AddArrow: xbreak clamped to bottom-line span
    // (approx rect inset), 45-degree clamp moves xbreak, tip at arrowX.
    qreal xb = qBound(rect.left() + 19.0, qreal(fc.x()), rect.right() - 19.0);
    if (rect.width() <= 38)
      xb = rect.center().x();
    const qreal bottomY = rect.bottom() - 1;
    qreal tipY = spr.top() - 13;
    if (tipY - bottomY < 7)
      tipY = bottomY + 7;
    const qreal dy = tipY - bottomY;
    if (std::abs(fc.x() - xb) > dy)
      xb = fc.x() - (fc.x() > xb ? dy : -dy);
    const QPointF tip(fc.x(), tipY);
    tail.segs.append(QLineF(QPointF(xb - 5.3, bottomY), tip));
    tail.segs.append(QLineF(QPointF(xb + 5.3, bottomY), tip));
    tail.halfWidth = 2; // pen + spline slack
    return tail;
  };
  // Does this tail touch the painted bounds box?
  auto tailHitsBox = [&](const Tail &tail, const QRect &box) {
    const QRectF rf =
        QRectF(box).adjusted(-tail.halfWidth, -tail.halfWidth,
                             tail.halfWidth, tail.halfWidth);
    for (const QLineF &seg : tail.segs)
      if (segHitsRect(seg, rf))
        return true;
    return false;
  };
  for (int i = 0; i < nb; ++i) {
    Balloon &b = balloons[i];
    const PanelCharacter *speaker = nullptr;
    for (const PanelCharacter &ch : characters)
      if (ch.nick.compare(b.speaker, Qt::CaseInsensitive) == 0)
        speaker = &ch;
    if (!speaker && !characters.isEmpty())
      speaker = &characters.first();
    const QRect sprite = speaker ? speaker->bodyRect : QRect();
    const QPoint face = speaker ? speaker->facePoint : QPoint(W / 2, H / 2);
    const int arrowX = face.x();

    // GetCloudEstimate(): goal width from text area / available height,
    // randomized; x randomized so the balloon overlaps arrowX.
    const int len = b.textLengthPx();
    const int lineHeight = qMax(1, b.lineHeightPx());
    const int area = int(1.3 * len * (lineHeight + lineHeight));
    const int maxWidth = freeRect.width();
    int goalWidth;
    if (len <= 33) { // ONELINETHRESHOLD = 500 twips
      goalWidth = len;
    } else {
      int lowestBottom = freeRect.top();
      for (const QRect &cb : cloudBoxes)
        lowestBottom = qMax(lowestBottom, cb.bottom());
      int potentialHeight = freeRect.bottom() - lowestBottom + minHook;
      potentialHeight = qMax(potentialHeight, lineHeight);
      int minWidth = area / potentialHeight;
      minWidth = qMax(minWidth, b.widestWordPx());
      minWidth = qMin(minWidth, maxWidth);
      goalWidth = minWidth + int(randfloat() * qMax(0, maxWidth - minWidth));
    }
    const int fudge = 18; // +200 twips fudge (plus pen room)
    goalWidth = qMin(goalWidth + fudge, maxWidth);
    goalWidth = qMin(goalWidth, len + fudge);
    goalWidth = qMax(goalWidth, qMin(maxWidth, b.widestWordPx() + fudge));

    int left;
    if (b.kind == BalloonKind::Action) {
      left = freeRect.left();
    } else {
      const int leftLimit = arrowX - goalWidth;
      int startX = leftLimit + int(randfloat() * goalWidth);
      if (startX < freeRect.left())
        startX = freeRect.left();
      if (startX + goalWidth > freeRect.right())
        startX = freeRect.right() - goalWidth + 1;
      left = startX;
    }

    // GetInterveningBBox() (panel.cpp:167): the new balloon is shifted /
    // narrowed into the clearance between earlier balloons' route regions
    // (QueryRouteRgn, balloon.cpp:1358), and its top is docked below the
    // cloud bbox bottom of every earlier balloon it overlaps horizontally
    // (Dock() allowance = TOPBORDER+YBORDER+HWAVEHEIGHT, balloon.cpp:568),
    // no higher than the top of earlier balloons entirely to its left.
    // LayoutBalloon() fails when the cloud bottom leaves less than
    // MINHOOKHEIGHT (panel.cpp:941) and AddLine() retries in a new panel
    // (panel.cpp:1110). We do the same shift/narrow/stack, with painted
    // bounds (cloudBox) so clouds cannot touch, and per Paige's direction
    // ("bubble overlap = too many in one frame") if no placement keeps
    // cloud and tail clear of earlier balloons, layout fails and the
    // caller breaks to a new frame.
    auto placeAt = [&](int candLeft, int candWidth, QRect &outSlot,
                       QRect &outBox, Tail &outTail) {
      int candTop = freeRect.top();
      for (const QRect &cb : cloudBoxes) {
        if (cb.right() < candLeft - paintMargin)
          candTop = qMax(candTop, cb.top() + paintMargin);
        else if (cb.left() <= candLeft + candWidth + paintMargin)
          candTop = qMax(candTop, cb.bottom() + 1 + paintMargin);
      }
      // Natural (uncapped) cloud height.
      const QSize sz = b.measure(QRect(candLeft, candTop, candWidth, 100000));
      outSlot = QRect(candLeft, candTop, qMax(sz.width(), 1),
                      qMax(sz.height(), 1));
      // Simulate the real layout: Balloon::layout re-measures at the slot
      // width, so the painted rect can differ from the slot, and text can
      // spill (rest) if rewrapping needs more lines. Check the real rect.
      Balloon sim = b;
      sim.layout(outSlot, sprite, face);
      if (nb > 1 && !sim.rest.isEmpty())
        return false;
      outBox = cloudBox(sim.rect);
      outTail = tailFor(b, sim.rect, sprite, face);
      if (sim.rect.bottom() > freeRect.bottom() - minHook)
        return false;
      for (const QRect &cb : cloudBoxes) {
        if (outBox.intersects(cb)) // cloud vs cloud
          return false;
        if (tailHitsBox(outTail, cb)) // this tail vs earlier cloud
          return false;
      }
      for (const Tail &t : tails)
        if (tailHitsBox(t, outBox)) // earlier tail vs this cloud
          return false;
      return true;
    };

    QRect slot, box;
    Tail tail;
    bool placedOk = placeAt(left, goalWidth, slot, box, tail);
    if (!placedOk && nb > 1) {
      // Reroute like GetInterveningBBox: shift x (nearest first), then
      // narrow/widen into the clearance, until something fits clear.
      const int minWidth = qMin(maxWidth, b.widestWordPx() + fudge);
      QVector<int> widths;
      for (int w = minWidth; w <= maxWidth; w += 24)
        widths.append(w);
      if (!widths.contains(maxWidth))
        widths.append(maxWidth);
      std::sort(widths.begin(), widths.end(), [&](int a, int c) {
        return std::abs(a - goalWidth) < std::abs(c - goalWidth);
      });
      for (int w : widths) {
        QVector<int> cands;
        if (b.kind == BalloonKind::Action) {
          cands.append(freeRect.left());
        } else {
          for (int cand = freeRect.left();
               cand + w <= freeRect.right() + 1; cand += 8)
            cands.append(cand);
          std::sort(cands.begin(), cands.end(), [&](int a, int c) {
            return std::abs(a - left) < std::abs(c - left);
          });
        }
        for (int cand : cands) {
          if (w == goalWidth && cand == left)
            continue;
          if (placeAt(cand, w, slot, box, tail)) {
            placedOk = true;
            break;
          }
        }
        if (placedOk)
          break;
      }
    }
    if (!placedOk && nb > 1) {
      // Doesn't fit this frame (height, or cloud/tail would overlap
      // another person's balloon): caller discards the merged panel,
      // starts a new one, and retries (AddLine, panel.cpp:1110).
      fits = false;
      return false;
    }
    if (nb == 1 && slot.bottom() > freeRect.bottom() - minHook) {
      // ForceFitBalloon(): full free rect (top half only), split overflow
      // into a continuation panel.
      slot = freeRect;
    }
    b.layout(slot, sprite, face);
    if (!b.rest.isEmpty()) {
      BalloonContinuation c;
      c.kind = b.kind;
      c.speaker = b.speaker;
      c.text = b.rest;
      leftovers.append(c);
    }
    cloudBoxes.append(cloudBox(b.rect));
    tails.append(tailFor(b, b.rect, sprite, face));
  }
  // Final pairwise guarantee: no cloud touches another cloud, and no tail
  // touches another person's cloud. (Reordering bodies on merge can move
  // arrowX under an already-placed balloon.) Any hit means this frame is
  // overcrowded -- fail so the caller breaks to a new frame.
  if (nb > 1) {
    for (int i = 0; i < nb; ++i) {
      for (int j = 0; j < nb; ++j) {
        if (i == j)
          continue;
        if ((i < j && cloudBoxes[i].intersects(cloudBoxes[j])) ||
            tailHitsBox(tails[i], cloudBoxes[j])) {
          fits = false;
          return false;
        }
      }
    }
  }
  return true;
}

QImage ComicPanel::render() const {
  QImage img(size, QImage::Format_ARGB32);
  img.fill(Qt::white);

  QPainter p(&img);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.setRenderHint(QPainter::Antialiasing, true);

  if (!backdrop.isNull()) {
    // AdjustArtToCoord(): when bodies zoom in, the backdrop zooms with
    // them, anchored so the floor line (maxBodyHeight from bottom) stays.
    if (backdropZoom > 1.0) {
      const double f = 1.0 / backdropZoom;
      const int sw = qRound(backdrop.width() * f);
      const int sh = qRound(backdrop.height() * f);
      const int sx = (backdrop.width() - sw) / 2;
      const int sy = backdrop.height() - sh;
      p.drawImage(QRect(QPoint(0, 0), size), backdrop,
                  QRect(sx, sy, sw, sh));
    } else {
      p.drawImage(QRect(QPoint(0, 0), size), backdrop);
    }
  }
  // else: white background (CBackDrop::Draw fallback)

  for (const PanelCharacter &ch : characters) {
    if (ch.bodyScaled.isNull())
      continue;
    if (ch.flip)
      p.drawImage(ch.bodyRect.topLeft(), ch.bodyScaled.mirrored(true, false));
    else
      p.drawImage(ch.bodyRect.topLeft(), ch.bodyScaled);
  }

  // Elements drawn tail-to-head: first balloon on top (CUnitPanel::Draw).
  for (int i = balloons.size() - 1; i >= 0; --i)
    balloons[i].paint(&p);

  // Border last, pen = 2*m_borderWidth = 120 twips = 8px at 96dpi
  // (device-fixed like the font, not panel-relative), centered on edge.
  const qreal penW = 8.0;
  p.setPen(QPen(Qt::black, penW));
  p.setBrush(Qt::NoBrush);
  p.drawRect(QRectF(img.rect()).adjusted(penW / 2, penW / 2, -penW / 2,
                                         -penW / 2));
  p.end();
  return img;
}
