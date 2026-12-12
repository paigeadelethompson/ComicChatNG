#include "roomwidget.h"
#include "artmanager.h"
#include "avatar.h"
#include "backdrop.h"
#include "emotionpicker.h"
#include "pageview.h"
#include "panel.h"
#include "rules.h"

#include <QAbstractItemView>
#include <QAction>
#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

#include "icons.h"

RoomWidget::RoomWidget(const QString &channel, ArtManager *art,
                       AppSettings *settings, IrcClient *irc, QWidget *parent)
    : QWidget(parent), m_channel(channel), m_art(art), m_settings(settings),
      m_irc(irc), m_roomBackdrop(settings->backdropName) {
  m_pageView = new PageView;
  m_comicScroll = new QScrollArea;
  m_comicScroll->setWidget(m_pageView);
  m_comicScroll->setWidgetResizable(false);
  m_comicScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_comicScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_comicScroll->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_comicScroll, &QScrollArea::customContextMenuRequested, this,
          &RoomWidget::showRoomMenu);
  // Redraw/reflow the comic strip when the window (and therefore the scroll
  // viewport) changes size.
  m_comicScroll->viewport()->installEventFilter(this);

  m_textView = new QPlainTextEdit;
  m_textView->setReadOnly(true);
  m_textView->setMaximumBlockCount(5000);

  m_members = new QListWidget;
  m_members->setMinimumWidth(150);
  m_members->setIconSize(QSize(44, 44));
  // Multi-select: the highlighted members are who you are talking to (the
  // original client copied this selection into the "T" annotation bytes).
  m_members->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_members->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_members, &QListWidget::customContextMenuRequested, this,
          &RoomWidget::showMemberMenu);
  connect(m_members, &QListWidget::itemDoubleClicked, this,
          [this](QListWidgetItem *item) {
            const QString nick = item->data(Qt::UserRole).toString();
            if (m_irc && m_irc->isConnected())
              m_irc->requestProfile(nick);
          });

  m_preview = new QLabel;
  m_preview->setAlignment(Qt::AlignCenter);
  m_preview->setMinimumHeight(140);
  m_preview->setStyleSheet(
      QStringLiteral("QLabel { background: #ddd; border: 1px solid #888; }"));

  m_emotionPicker = new EmotionPicker;
  connect(m_emotionPicker, &EmotionPicker::emotionChanged, this,
          &RoomWidget::onEmotionChanged);
  connect(this, &RoomWidget::clearHistoryRequested, this,
          [this] { m_textView->clear(); });

  auto *right = new QWidget;
  auto *rightLay = new QVBoxLayout(right);
  rightLay->setContentsMargins(0, 0, 0, 0);
  rightLay->addWidget(new QLabel(tr("Members")));
  rightLay->addWidget(m_members, 1);
  rightLay->addWidget(new QLabel(tr("You")));
  rightLay->addWidget(m_preview);
  rightLay->addWidget(m_emotionPicker);
  rightLay->setStretchFactor(m_emotionPicker, 0);

  auto *centerSplit = new QSplitter(Qt::Vertical);
  centerSplit->addWidget(m_comicScroll);
  centerSplit->addWidget(m_textView);
  centerSplit->setStretchFactor(0, 4);
  centerSplit->setStretchFactor(1, 1);

  m_mainSplit = new QSplitter(Qt::Horizontal);
  m_mainSplit->addWidget(centerSplit);
  m_mainSplit->addWidget(right);
  m_mainSplit->setStretchFactor(0, 4);
  m_mainSplit->setStretchFactor(1, 1);

  m_sayEdit = new QLineEdit;
  m_sayEdit->setPlaceholderText(tr("Say something…"));
  auto *sendBtn = new QPushButton(tr("Send"));
  connect(m_sayEdit, &QLineEdit::returnPressed, this, &RoomWidget::sendSay);
  connect(sendBtn, &QPushButton::clicked, this, &RoomWidget::sendSay);

  // The classic Chat "action" buttons: Say / Think / Whisper / Action,
  // with the original balloon pictures from res\balloons.bmp.
  struct ModeButton {
    int mode;
    const char *tip;
    int icon;
  };
  const ModeButton modes[] = {
      {0, QT_TR_NOOP("Say"), 0},
      {1, QT_TR_NOOP("Think"), 1},
      {2, QT_TR_NOOP("Whisper"), 2},
      {3, QT_TR_NOOP("Action"), 3},
  };
  QButtonGroup *modeGroup = new QButtonGroup(this);
  modeGroup->setExclusive(true);
  QToolButton *sayBtn = nullptr;
  for (const ModeButton &mb : modes) {
    QToolButton *b = new QToolButton;
    b->setIcon(icons::saybar(mb.icon));
    b->setCheckable(true);
    b->setToolTip(tr(mb.tip));
    b->setAutoRaise(true);
    modeGroup->addButton(b, mb.mode);
    if (mb.mode == 0)
      sayBtn = b;
  }
  connect(modeGroup, &QButtonGroup::idClicked, this,
          [this](int id) { m_sayMode = id; });

  auto *sayRow = new QHBoxLayout;
  sayRow->setSpacing(2);
  sayRow->addWidget(modeGroup->button(0));
  sayRow->addWidget(modeGroup->button(1));
  sayRow->addWidget(modeGroup->button(2));
  sayRow->addWidget(modeGroup->button(3));
  sayRow->addWidget(m_sayEdit, 1);
  sayRow->addWidget(sendBtn);
  if (sayBtn)
    sayBtn->setChecked(true);

  auto *layout = new QVBoxLayout(this);
  layout->addWidget(m_mainSplit, 1);
  layout->addLayout(sayRow);

  setComicMode(m_settings->comicView);

  if (m_irc) {
    m_irc->setSelfAvatar(m_settings->avatarName);
    m_irc->setSelfEmotion(m_selfEmotion);
    m_irc->setSelfProfile(m_settings->realName);
  }
  m_userAvatars.insert(m_settings->nick.toLower(), m_settings->avatarName);
  refreshSelfPreview();

  // Show the title card immediately, before anyone has spoken.
  if (m_settings->comicView)
    updateTitlePanel();
}

void RoomWidget::setComicMode(bool on) {
  m_comicScroll->setVisible(on);
  m_textView->setVisible(!on);
}

void RoomWidget::appendText(const QString &line) {
  m_textView->appendPlainText(line);
}

QString RoomWidget::memberNick(int row) const {
  QListWidgetItem *item = m_members->item(row);
  return item ? item->data(Qt::UserRole).toString() : QString();
}

int RoomWidget::memberRow(const QString &nick) const {
  for (int i = 0; i < m_members->count(); ++i)
    if (memberNick(i).compare(nick, Qt::CaseInsensitive) == 0)
      return i;
  return -1;
}

bool RoomWidget::isOperator(const QString &nick) const {
  const QString st = m_memberStatus.value(nick.toLower());
  return st.contains(QLatin1Char('@')) || st.contains(QLatin1Char('~')) ||
         st.contains(QLatin1Char('&'));
}

void RoomWidget::sortMembers() {
  // Original order: operators, then speakers, then spectators, alpha
  // within each (GetSort/GetSortPosition in memblst.cpp). Voice counts as
  // speaker. Selection (talk-tos) is preserved across the re-sort.
  auto rank = [this](const QString &nick) {
    const QString st = m_memberStatus.value(nick.toLower());
    if (st.contains(QLatin1Char('@')) || st.contains(QLatin1Char('~')) ||
        st.contains(QLatin1Char('&')))
      return 0;
    if (st.contains(QLatin1Char('%')))
      return 1;
    if (st.contains(QLatin1Char('+')))
      return 2;
    return 3;
  };
  QSet<QString> selected;
  for (QListWidgetItem *item : m_members->selectedItems())
    selected.insert(item->data(Qt::UserRole).toString().toLower());
  QList<QListWidgetItem *> items;
  while (m_members->count() > 0)
    items.append(m_members->takeItem(0));
  std::sort(items.begin(), items.end(),
            [&](QListWidgetItem *a, QListWidgetItem *b) {
              const QString na = a->data(Qt::UserRole).toString();
              const QString nb = b->data(Qt::UserRole).toString();
              if (rank(na) != rank(nb))
                return rank(na) < rank(nb);
              return na.compare(nb, Qt::CaseInsensitive) < 0;
            });
  for (QListWidgetItem *item : items) {
    m_members->addItem(item);
    item->setSelected(
        selected.contains(item->data(Qt::UserRole).toString().toLower()));
  }
}

void RoomWidget::ensureMember(const QString &nick, const QString &status) {
  const int existing = memberRow(nick);
  if (existing >= 0) {
    if (!status.isEmpty()) {
      m_memberStatus.insert(nick.toLower(), status);
      m_members->item(existing)->setText(status.left(1) + nick);
      sortMembers();
    }
    return;
  }
  auto *item = new QListWidgetItem(status.left(1) + nick);
  item->setData(Qt::UserRole, nick);
  m_members->addItem(item);
  if (!status.isEmpty())
    m_memberStatus.insert(nick.toLower(), status);
  if (!m_userAvatars.contains(nick.toLower()))
    m_userAvatars.insert(nick.toLower(), m_art->nextAvatarName());
  applyMemberIcon(memberRow(nick));
  sortMembers();
  if (m_settings->comicView && m_titleDone)
    updateTitlePanel();
}

void RoomWidget::applyMemberIcon(int row) {
  QListWidgetItem *item = m_members->item(row);
  if (!item)
    return;
  const QString name = m_userAvatars.value(memberNick(row).toLower());
  if (name.isEmpty()) {
    item->setIcon(QIcon());
    return;
  }
  if (Avatar *av = m_art->avatar(name)) {
    const QImage icon = av->iconImage();
    if (!icon.isNull())
      item->setIcon(QPixmap::fromImage(
          icon.scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
  }
}

void RoomWidget::removeMember(const QString &nick) {
  const int row = memberRow(nick);
  if (row >= 0)
    delete m_members->takeItem(row);
  m_memberStatus.remove(nick.toLower());
  m_userTalkTos.remove(nick.toLower());
  if (m_whisperTarget.compare(nick, Qt::CaseInsensitive) == 0)
    m_whisperTarget.clear();
  if (m_settings->comicView && m_titleDone)
    updateTitlePanel();
}

QString RoomWidget::avatarFor(const QString &nick) const {
  return m_userAvatars.value(nick.toLower(), m_settings->avatarName);
}

void RoomWidget::sendSay() {
  const QString text = m_sayEdit->text().trimmed();
  if (text.isEmpty())
    return;

  const bool localOnly =
      m_channel.compare(QStringLiteral("#local"), Qt::CaseInsensitive) == 0 ||
      !m_irc || !m_irc->isConnected();
  // Whoever is highlighted in the member list is who we're talking at — the
  // original client copied the list selection into the "T" annotation bytes.
  const QStringList talkTos = selectedTalkTos();
  // Remember who we addressed: the server never echoes our own "T" annotation
  // back, so the panel would otherwise not include the person we talked to.
  m_userTalkTos[m_settings->nick.toLower()] = talkTos;

  if (text.startsWith(QLatin1Char('/'))) {
    const QString cmd = text.mid(1);
    if (cmd.startsWith(QLatin1String("me "), Qt::CaseInsensitive)) {
      const QString act = cmd.mid(3);
      if (localOnly) {
        // nothing to send offline
      } else if (m_settings->comicView) {
        m_irc->sendComicMessage(m_channel, act, ComicMode::Action, talkTos);
      } else {
        m_irc->sendAction(m_channel, act);
      }
      onAction(m_channel, m_settings->nick, act);
    } else if (cmd.startsWith(QLatin1String("think "), Qt::CaseInsensitive)) {
      const QString thought = cmd.mid(6);
      if (!localOnly) {
        if (m_settings->comicView)
          m_irc->sendComicMessage(m_channel, thought, ComicMode::Think,
                                  talkTos);
        else
          m_irc->sendAction(m_channel,
                            QStringLiteral("thinks:  %1").arg(thought));
      }
      onThink(m_channel, m_settings->nick, thought);
    } else if (cmd.startsWith(QLatin1String("appear "), Qt::CaseInsensitive)) {
      const QString name = cmd.mid(7).trimmed();
      if (name.isEmpty()) {
        appendText(tr("/appear <avatar>"));
      } else if (!m_art->avatarOrRandom(name)) {
        appendText(tr("no such art: %1").arg(name));
      } else {
        m_settings->avatarName = name;
        m_settings->save();
        m_userAvatars.insert(m_settings->nick.toLower(), name);
        if (m_irc)
          m_irc->setSelfAvatar(name);
        if (!localOnly)
          m_irc->announceAppearance(m_channel, name);
        onAppearsAs(m_settings->nick, name);
        appendText(tr("* you now appear as %1").arg(name));
      }
    } else if (cmd.startsWith(QLatin1String("whisper "), Qt::CaseInsensitive)) {
      const QString rest = cmd.mid(7);
      const int sp = rest.indexOf(QLatin1Char(' '));
      const QString who = sp >= 0 ? rest.left(sp) : rest;
      const QString wtext = sp >= 0 ? rest.mid(sp + 1) : QString();
      if (who.isEmpty() || wtext.isEmpty()) {
        appendText(tr("/whisper <nick> <message>"));
      } else {
        if (!localOnly) {
          if (m_settings->comicView)
            m_irc->sendComicMessage(who, wtext, ComicMode::Whisper, {who});
          else
            m_irc->sendPrivmsg(who, wtext);
        }
        onWhisper(m_settings->nick, who, wtext);
        appendText(QStringLiteral("[whisper to %1] %2").arg(who, wtext));
      }
    } else if (!localOnly) {
      m_irc->sendRaw(cmd);
      appendText(QStringLiteral(">>> %1").arg(cmd));
    } else {
      appendText(tr("(offline) /%1").arg(cmd));
    }
  } else {
    const bool comic = m_settings->comicView && !localOnly;
    if (m_sayMode == 3) {
      if (comic)
        m_irc->sendComicMessage(m_channel, text, ComicMode::Action, talkTos);
      else if (!localOnly)
        m_irc->sendAction(m_channel, text);
      onAction(m_channel, m_settings->nick, text);
    } else if (m_sayMode == 1) {
      if (comic)
        m_irc->sendComicMessage(m_channel, text, ComicMode::Think, talkTos);
      else if (!localOnly)
        m_irc->sendAction(m_channel, QStringLiteral("thinks:  %1").arg(text));
      onThink(m_channel, m_settings->nick, text);
    } else if (m_sayMode == 2) {
      // Whisper recipients are the selected members (original
      // g_rgpuiWhisperees, sent one private message each with the full
      // recipient list in the T annotation); the right-click target is
      // only a fallback when nothing is selected.
      QStringList targets = talkTos;
      if (targets.isEmpty() && !m_whisperTarget.isEmpty())
        targets = {m_whisperTarget};
      if (!targets.isEmpty()) {
        for (const QString &who : targets) {
          if (comic)
            m_irc->sendComicMessage(who, text, ComicMode::Whisper, targets);
          else if (!localOnly)
            m_irc->sendPrivmsg(who, text);
        }
        onWhisper(m_settings->nick, targets.first(), text);
        appendText(QStringLiteral("[whisper to %1] %2")
                       .arg(targets.join(QStringLiteral(", ")), text));
      } else {
        appendText(tr("[whisper] Select member(s) in the list, or "
                      "right-click a member and choose “Whisper…”."));
      }
    } else {
      if (comic)
        m_irc->sendComicMessage(m_channel, text, ComicMode::Say, talkTos);
      else if (!localOnly)
        m_irc->sendPrivmsg(m_channel, text);
      onPrivmsg(m_channel, m_settings->nick, text);
    }
  }
  m_sayEdit->clear();
}

void RoomWidget::addComicLine(const QString &nick, const QString &text,
                              bool isAction) {
  addComicBalloon(nick,
                  isAction ? QStringLiteral("* %1 %2").arg(nick, text) : text,
                  isAction ? BalloonKind::Action : BalloonKind::Say);
}

void RoomWidget::addComicBalloon(const QString &nick, const QString &text,
                                 BalloonKind kind, int depth, bool forceNew) {
  constexpr int kMaxBalloonsPerPanel = 5;

  // The very first frame is preceded by the comic-strip title card
  // ("<title> / STARRING / <avatar> <nick> …"), like the original client.
  if (!m_titleDone)
    updateTitlePanel();

  bool merging = false;
  ComicPanel panel;
  ComicPanel lastPanel;
  if (!forceNew && m_pageView->panelCount() > 0) {
    lastPanel = m_pageView->lastPanel();
    // AddLine(): clone/merge unless action box, 5 elements already, or the
    // speaker is already in the panel.
    if (lastPanel.balloons.size() < kMaxBalloonsPerPanel &&
        !lastPanel.containsSpeaker(nick) && kind != BalloonKind::Action) {
      panel = lastPanel;
      merging = true;
    }
  }

  if (Backdrop *bd = m_art->backdrop(m_roomBackdrop))
    panel.backdrop = bd->image();
  else if (Backdrop *bd = m_art->defaultBackdrop())
    panel.backdrop = bd->image();

  // Only speakers are in the frame (LayoutAvatars drops non-speakers),
  // plus anyone the speaker was addressing ("T" annotation) via
  // AddTalkTos(), capped at 5 bodies.
  QStringList actors = panelForActors(nick);
  const QStringList targets = talkTosFor(nick);
  for (const QString &t : targets) {
    bool have = false;
    for (const QString &a : actors) {
      if (a.compare(t, Qt::CaseInsensitive) == 0) {
        have = true;
        break;
      }
    }
    if (!have && !panel.containsSpeaker(t) && actors.size() < 5)
      actors.append(t);
  }

  for (const QString &actor : actors) {
    if (panel.containsSpeaker(actor))
      continue;
    PanelCharacter ch;
    ch.nick = actor;
    ch.avatarName = avatarFor(actor);
    if (actor.compare(nick, Qt::CaseInsensitive) == 0 && !targets.isEmpty())
      ch.talkTo = targets.first();
    const QString actorKey = actor.toLower();
    if (actor.compare(m_settings->nick, Qt::CaseInsensitive) == 0 &&
        m_selfEmotion.intensity > 0.01f) {
      ch.emotion = m_selfEmotion;
    } else if (actor.compare(nick, Qt::CaseInsensitive) == 0) {
      // Prefer the emotion the peer transmitted in its annotation; fall back
      // to the Comic Chat text heuristics.
      ch.emotion = m_userEmotions.contains(actorKey)
                       ? m_userEmotions.value(actorKey)
                       : EmotionRules::analyze(text);
    } else {
      ch.emotion = {0.f, 0.f};
    }
    if (Avatar *av = m_art->avatarOrRandom(ch.avatarName)) {
      RenderedBody body = av->renderForEmotion(ch.emotion);
      ch.body = body.image;
      ch.faceTip = body.faceTip;
      m_userAvatars.insert(actor.toLower(), av->fileName());
    }
    panel.characters.append(ch);
  }

  Balloon balloon;
  balloon.kind = kind;
  balloon.speaker = nick;
  balloon.text = text;
  panel.balloons.append(balloon);

  if (merging)
    m_pageView->replaceLastPanel(panel);
  else
    m_pageView->addPanel(panel);

  // LayoutBalloons() failed: the balloon doesn't fit this frame, so the
  // original discards the merged panel, starts a new one, and retries.
  if (merging && !m_pageView->lastPanel().fits) {
    m_pageView->replaceLastPanel(lastPanel);
    addComicBalloon(nick, text, kind, depth, /*forceNew=*/true);
    return;
  }

  // A message too long for its frame is not cut off: the overflow is queued as
  // a continuation panel, exactly like the original Comic Chat did.
  if (depth < 6) {
    const ComicPanel shown = m_pageView->lastPanel();
    for (const BalloonContinuation &c : shown.leftovers)
      addComicBalloon(c.speaker, c.text, c.kind, depth + 1);
  }
  // Keep the newest panel in view.
  QTimer::singleShot(0, this, [this] {
    QScrollBar *sb = m_comicScroll->verticalScrollBar();
    sb->setValue(sb->maximum());
  });
}

void RoomWidget::onEmotionChanged(const Emotion &e) {
  m_selfEmotion = e;
  if (m_irc)
    m_irc->setSelfEmotion(e);
  refreshSelfPreview();
}

void RoomWidget::refreshSelfPreview() {
  // The emote-picker preview is *you*: always the currently selected
  // character, not whatever avatar the room last recorded for your nick.
  const QString name = m_settings->avatarName;
  if (Avatar *av = m_art->avatar(name)) {
    const QImage img = av->renderForEmotion(m_selfEmotion).image;
    if (!img.isNull())
      m_preview->setPixmap(QPixmap::fromImage(
          img.scaled(96, 120, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
  }
}

QStringList RoomWidget::panelForActors(const QString &speaker) {
  // FetchSpeaker() only; earlier speakers stay via panel cloning, and
  // talk-tos are added separately. No gratuitous previous speaker.
  m_previousSpeaker = speaker;
  return {speaker};
}

void RoomWidget::applySettings() {
  m_roomBackdrop = m_settings->backdropName;
  m_userAvatars.insert(m_settings->nick.toLower(), m_settings->avatarName);
  refreshSelfPreview();
}

void RoomWidget::setSelfAvatar(const QString &name) {
  if (!m_art->avatarOrRandom(name))
    return;
  m_settings->avatarName = name;
  m_settings->save();
  m_userAvatars.insert(m_settings->nick.toLower(), name);
  if (m_irc)
    m_irc->setSelfAvatar(name);
  const bool local =
      m_channel.compare(QStringLiteral("#local"), Qt::CaseInsensitive) == 0;
  if (m_irc && m_irc->isConnected() && !local)
    m_irc->announceAppearance(m_channel, name);
  onAppearsAs(m_settings->nick, name);
  refreshSelfPreview();
  updateTitlePanel();
}

void RoomWidget::updateTitlePanel() {
  if (m_comicsTitle.isEmpty()) {
    // The same random caption pool the original client shipped.
    static const char *const kTitles[] = {
        "EVERYONE'S A COMIC",
        "DOGGY DOGGY WAH WAH",
        "YOU SHOULDA BEEN THERE",
        "NO EXIT",
        "WISH YOU WERE HERE",
        "DEEPEST DARKEST DESIRES",
        "JUST US CHUMPS",
        "SIGHTED IN CYBERSPACE",
        "THE GANG'S ALL HERE",
        "BORN TO CHAT",
        "NETWORKED NERDS",
        "VIRTUALLY VACUOUS",
        "IF I ONLY HAD A BRAIN",
        "SLUMBER PARTY",
        "MEET MARKET",
        "MICROSOFT CHAT",
    };
    const int n = int(sizeof(kTitles) / sizeof(kTitles[0]));
    m_comicsTitle =
        QString::fromLatin1(kTitles[QRandomGenerator::global()->bounded(n)]);
  }

  QVector<PageView::TitleStar> stars;
  auto addStar = [&](const QString &nick) {
    if (nick.isEmpty())
      return;
    for (const PageView::TitleStar &s : stars) {
      if (s.nick.compare(nick, Qt::CaseInsensitive) == 0)
        return;
    }
    PageView::TitleStar st;
    st.nick = nick;
    if (Avatar *av = m_art->avatar(avatarFor(nick))) {
      st.icon = av->iconImage();
      if (st.icon.isNull())
        st.icon = av->renderForEmotion(Emotion(0.f, 0.f)).image;
    }
    stars.append(st);
  };

  addStar(m_settings->nick);
  for (int i = 0; i < m_members->count(); ++i)
    addStar(memberNick(i));

  m_pageView->setTitle(m_comicsTitle, stars);
  m_titleDone = true;
}

void RoomWidget::showRoomMenu(const QPoint &gpos) {
  QMenu menu(this);

  // Same layout as the original Comic Chat "View" context menu.
  connect(menu.addAction(tr("&Copy\tCtrl+C")), &QAction::triggered, this,
          [this] {
            if (m_textView)
              m_textView->copy();
          });
  connect(menu.addAction(tr("Clear &History")), &QAction::triggered, this,
          [this] {
            if (m_textView)
              m_textView->clear();
            m_pageView->clear();
          });

  menu.addSeparator();

  QAction *comic = menu.addAction(tr("Comic Stri&p"));
  comic->setCheckable(true);
  comic->setChecked(m_settings->comicView);
  connect(comic, &QAction::toggled, this, &RoomWidget::setComicMode);

  QAction *text = menu.addAction(tr("Plain Te&xt"));
  text->setCheckable(true);
  text->setChecked(!m_settings->comicView);
  connect(text, &QAction::toggled, this, &RoomWidget::setComicMode);

  menu.addSeparator();
  connect(menu.addAction(tr("&Room Properties...")), &QAction::triggered, this,
          &RoomWidget::showRoomProperties);

  // Comic Chat's appearance swap lives in a sub-menu of its own, below the
  // original items.
  menu.addSeparator();
  QMenu *charMenu = menu.addMenu(tr("&Character"));
  for (const QString &name : m_art->avatarNames()) {
    QAction *a = charMenu->addAction(name);
    a->setCheckable(true);
    a->setChecked(name.compare(m_settings->avatarName, Qt::CaseInsensitive) ==
                  0);
    connect(a, &QAction::triggered, this,
            [this, name] { setSelfAvatar(name); });
  }
  QMenu *bMenu = menu.addMenu(tr("&Backdrop"));
  for (const QString &name : m_art->backdropNames()) {
    QAction *a = bMenu->addAction(name);
    a->setCheckable(true);
    a->setChecked(name.compare(m_roomBackdrop, Qt::CaseInsensitive) == 0);
    connect(a, &QAction::triggered, this, [this, name] {
      // Changing your own backdrop is local. The original only told the
      // room on the explicit admin "sync backdrop" command
      // (OnAdminBgrndsync -> ChatSyncBackDrop), and receivers only
      // honoured it from operators.
      m_roomBackdrop = name;
      m_settings->backdropName = name;
      m_settings->save();
    });
  }
  connect(menu.addAction(tr("Sync Backdrop to Room")), &QAction::triggered,
          this, [this] {
            if (m_irc && m_irc->isConnected())
              m_irc->announceBackdrop(m_channel, m_roomBackdrop);
          });
  menu.exec(m_comicScroll->mapToGlobal(gpos));
}

void RoomWidget::showMemberMenu(const QPoint &pos) {
  QListWidgetItem *item = m_members->itemAt(pos);

  // Right-clicking empty space flips the list between List and Icon layout,
  // just like the member-list context menu in the original client.
  if (!item) {
    if (!m_settings->comicView)
      return;
    QMenu menu(this);
    const bool inIcon = m_members->viewMode() == QListView::IconMode;
    QAction *list = menu.addAction(tr("&List"));
    list->setCheckable(true);
    list->setChecked(!inIcon);
    connect(list, &QAction::triggered, this, [this] {
      m_members->setViewMode(QListView::ListMode);
      m_members->setIconSize(QSize(18, 18));
    });
    QAction *icon = menu.addAction(tr("&Icon"));
    icon->setCheckable(true);
    icon->setChecked(inIcon);
    connect(icon, &QAction::triggered, this, [this] {
      m_members->setViewMode(QListView::IconMode);
      m_members->setIconSize(QSize(44, 44));
    });
    menu.exec(m_members->viewport()->mapToGlobal(pos));
    return;
  }

  const QString nick = item->data(Qt::UserRole).toString();
  QMenu menu(this);
  const bool local =
      m_channel.compare(QStringLiteral("#local"), Qt::CaseInsensitive) == 0;
  const bool online = m_irc && m_irc->isConnected() && !local;

  connect(menu.addAction(tr("&Get Profile")), &QAction::triggered, this,
          [this, nick, online] {
            if (online)
              m_irc->requestProfile(nick);
            else
              appendText(
                  tr("[profile of %1 not available on this server]").arg(nick));
          });
  connect(
      menu.addAction(tr("Get &Identity")), &QAction::triggered, this,
      [this, nick, online] {
        if (online)
          m_irc->requestIdentity(nick);
        else
          appendText(
              tr("[identity of %1 not available on this server]").arg(nick));
      });
  QAction *whisper = menu.addAction(tr("&Whisper Box..."));
  whisper->setIcon(icons::saybar(2));
  connect(whisper, &QAction::triggered, this, [this, nick] {
    m_whisperTarget = nick;
    m_sayMode = 2;
    m_sayEdit->setFocus();
    appendText(tr("[whispering to %1]").arg(nick));
  });
  connect(menu.addAction(tr("Add to Notifi&cations...")), &QAction::triggered,
          this, [this, nick] {
            appendText(tr("[%1 added to notifications]").arg(nick));
          });
  QAction *ignore = menu.addAction(tr("&Ignore"));
  ignore->setCheckable(true);
  ignore->setChecked(m_ignored.contains(nick.toLower()));
  connect(ignore, &QAction::triggered, this, [this, nick] {
    const QString key = nick.toLower();
    if (m_ignored.contains(key)) {
      m_ignored.remove(key);
      appendText(tr("[%1 no longer ignored]").arg(nick));
    } else {
      m_ignored.insert(key);
      appendText(tr("[%1 ignored]").arg(nick));
    }
  });
  menu.addSeparator();
  connect(menu.addAction(tr("&Send E-mail")), &QAction::triggered, this,
          &RoomWidget::notImplemented);
  connect(menu.addAction(tr("Send &File...")), &QAction::triggered, this,
          &RoomWidget::notImplemented);
  connect(menu.addAction(tr("Visit H&ome Page")), &QAction::triggered, this,
          &RoomWidget::notImplemented);
  connect(menu.addAction(tr("Net&Meeting")), &QAction::triggered, this,
          &RoomWidget::notImplemented);
  menu.addSeparator();
  connect(menu.addAction(tr("&Version")), &QAction::triggered, this,
          &RoomWidget::notImplemented);
  connect(menu.addAction(tr("Lag &Time")), &QAction::triggered, this,
          &RoomWidget::notImplemented);
  connect(menu.addAction(tr("&Local Time")), &QAction::triggered, this,
          &RoomWidget::notImplemented);

  menu.exec(m_members->viewport()->mapToGlobal(pos));
}

void RoomWidget::showRoomProperties() {
  QDialog dlg(this);
  dlg.setWindowTitle(tr("%1 Properties").arg(m_channel));
  auto *form = new QFormLayout;
  form->addRow(tr("Room:"), new QLabel(m_channel));
  auto *topic = new QLineEdit(m_roomTopic);
  topic->setPlaceholderText(tr("Set the room topic"));
  form->addRow(tr("Topic:"), topic);
  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  auto *lay = new QVBoxLayout(&dlg);
  lay->addLayout(form);
  lay->addWidget(buttons);
  if (dlg.exec() != QDialog::Accepted)
    return;
  if (m_irc && m_irc->isConnected())
    m_irc->sendRaw(
        QStringLiteral("TOPIC %1 :%2").arg(m_channel, topic->text()));
  m_roomTopic = topic->text();
  appendText(tr("* Topic is: %1").arg(m_roomTopic));
}

void RoomWidget::notImplemented() {
  appendText(tr("[not supported by this server]"));
}

void RoomWidget::onPrivmsg(const QString &channel, const QString &nick,
                           const QString &text) {
  if (isIgnored(nick))
    return;
  const bool local =
      m_channel.compare(QStringLiteral("#local"), Qt::CaseInsensitive) == 0;
  if (!local) {
    if (channel.compare(m_channel, Qt::CaseInsensitive) != 0 &&
        channel.compare(m_settings->nick, Qt::CaseInsensitive) != 0)
      return;
  }
  ensureMember(nick);
  appendText(QStringLiteral("<%1> %2").arg(nick, text));
  if (m_settings->comicView)
    addComicLine(nick, text, false);
}

void RoomWidget::onAction(const QString &channel, const QString &nick,
                          const QString &text) {
  if (isIgnored(nick))
    return;
  const bool local =
      m_channel.compare(QStringLiteral("#local"), Qt::CaseInsensitive) == 0;
  if (!local && channel.compare(m_channel, Qt::CaseInsensitive) != 0)
    return;
  ensureMember(nick);
  appendText(QStringLiteral("* %1 %2").arg(nick, text));
  if (m_settings->comicView)
    addComicLine(nick, text, true);
}

void RoomWidget::onThink(const QString &channel, const QString &nick,
                         const QString &text) {
  if (isIgnored(nick))
    return;
  const bool local =
      m_channel.compare(QStringLiteral("#local"), Qt::CaseInsensitive) == 0;
  if (!local && channel.compare(m_channel, Qt::CaseInsensitive) != 0)
    return;
  ensureMember(nick);
  appendText(QStringLiteral("(%1 %2)").arg(nick, text));
  if (m_settings->comicView)
    addComicBalloon(nick, text, BalloonKind::Think);
}

void RoomWidget::onWhisper(const QString &sender, const QString &who,
                           const QString &text) {
  // Whisper shows a subtle balloon; the target isn't part of the panel.
  Q_UNUSED(who);
  if (isIgnored(sender))
    return;
  ensureMember(sender);
  if (m_settings->comicView)
    addComicBalloon(sender, text, BalloonKind::Whisper);
}

void RoomWidget::onUserJoined(const QString &channel, const QString &nick) {
  if (channel.compare(m_channel, Qt::CaseInsensitive) != 0)
    return;
  ensureMember(nick);
  // Self-join character announcement happens once, in MainWindow::
  // onChannelJoined (original: JoinEntry::Execute). Backdrop is never
  // announced on join.
  appendText(QStringLiteral("* %1 has joined %2").arg(nick, channel));
}

void RoomWidget::onUserParted(const QString &channel, const QString &nick,
                              const QString &reason) {
  if (channel.compare(m_channel, Qt::CaseInsensitive) != 0)
    return;
  removeMember(nick);
  appendText(QStringLiteral("* %1 has left (%2)").arg(nick, reason));
}

void RoomWidget::onUserQuit(const QString &nick, const QString &reason) {
  removeMember(nick);
  appendText(QStringLiteral("* %1 has quit (%2)").arg(nick, reason));
}

void RoomWidget::onNickChanged(const QString &oldNick, const QString &newNick) {
  const int row = memberRow(oldNick);
  if (row >= 0) {
    QListWidgetItem *item = m_members->item(row);
    item->setData(Qt::UserRole, newNick);
    item->setText(m_memberStatus.value(oldNick.toLower()).left(1) + newNick);
  }
  auto moveKey = [](auto &hash, const QString &o, const QString &n) {
    if (hash.contains(o))
      hash.insert(n, hash.take(o));
  };
  moveKey(m_userAvatars, oldNick.toLower(), newNick.toLower());
  moveKey(m_userEmotions, oldNick.toLower(), newNick.toLower());
  moveKey(m_userTalkTos, oldNick.toLower(), newNick.toLower());
  moveKey(m_memberStatus, oldNick.toLower(), newNick.toLower());
  if (m_ignored.remove(oldNick.toLower()))
    m_ignored.insert(newNick.toLower());
  if (m_whisperTarget.compare(oldNick, Qt::CaseInsensitive) == 0)
    m_whisperTarget = newNick;
  if (oldNick.compare(m_settings->nick, Qt::CaseInsensitive) == 0)
    m_settings->nick = newNick;
  sortMembers();
  appendText(QStringLiteral("* %1 is now known as %2").arg(oldNick, newNick));
}

void RoomWidget::onUserKicked(const QString &channel, const QString &kickee,
                              const QString &kicker, const QString &reason) {
  if (channel.compare(m_channel, Qt::CaseInsensitive) != 0)
    return;
  removeMember(kickee);
  appendText(tr("* %1 was kicked by %2 (%3)").arg(kickee, kicker, reason));
}

void RoomWidget::onUserModeChanged(const QString &channel, const QString &nick,
                                   QChar mode, bool added) {
  if (channel.compare(m_channel, Qt::CaseInsensitive) != 0)
    return;
  static const QHash<QChar, QChar> kPrefix = {
      {QLatin1Char('q'), QLatin1Char('~')}, {QLatin1Char('a'), QLatin1Char('&')},
      {QLatin1Char('o'), QLatin1Char('@')}, {QLatin1Char('h'), QLatin1Char('%')},
      {QLatin1Char('v'), QLatin1Char('+')}};
  const QChar prefix = kPrefix.value(mode);
  if (prefix.isNull())
    return;
  QString st = m_memberStatus.value(nick.toLower());
  st.remove(prefix);
  if (added)
    st.prepend(prefix);
  if (st.isEmpty())
    m_memberStatus.remove(nick.toLower());
  else
    m_memberStatus.insert(nick.toLower(), st);
  const int row = memberRow(nick);
  if (row >= 0)
    m_members->item(row)->setText(st.left(1) + nick);
  sortMembers();
  appendText(tr("* mode %1%2 %3")
                 .arg(added ? QStringLiteral("+") : QStringLiteral("-"),
                      QString(mode), nick));
}

void RoomWidget::onNamesList(const QString &channel, const QStringList &nicks) {
  if (channel.compare(m_channel, Qt::CaseInsensitive) != 0)
    return;
  const QSet<QString> wasSelected = [&] {
    QSet<QString> s;
    for (const QString &n : selectedTalkTos())
      s.insert(n.toLower());
    return s;
  }();
  m_members->clear();
  m_memberStatus.clear();
  for (const QString &raw : nicks) {
    QString n = raw;
    QString status;
    while (!n.isEmpty() && QStringLiteral("~&@%+").contains(n.at(0))) {
      status += n.at(0);
      n = n.mid(1);
    }
    if (!n.isEmpty())
      ensureMember(n, status);
  }
  for (int i = 0; i < m_members->count(); ++i)
    if (wasSelected.contains(memberNick(i).toLower()))
      m_members->item(i)->setSelected(true);
  if (m_settings->comicView)
    updateTitlePanel();
}

void RoomWidget::onAppearsAs(const QString &nick, const QString &avatarName) {
  if (isIgnored(nick))
    return;
  m_userAvatars.insert(nick.toLower(), avatarName);
  ensureMember(nick);
  applyMemberIcon(memberRow(nick));
  appendText(QStringLiteral("* %1 appears as %2").arg(nick, avatarName));
  if (nick.compare(m_settings->nick, Qt::CaseInsensitive) == 0)
    refreshSelfPreview();
  if (m_settings->comicView && m_titleDone)
    updateTitlePanel();
}

void RoomWidget::onBackdropAnnounce(const QString &nick,
                                    const QString &backdropName) {
  if (isIgnored(nick))
    return;
  // Original receivers only honoured BDrop from channel operators
  // (ProcessComment in protsupp.cpp); anyone else advertising a backdrop
  // is ignored, not applied.
  if (!isOperator(nick) &&
      nick.compare(m_settings->nick, Qt::CaseInsensitive) != 0)
    return;
  m_roomBackdrop = backdropName;
  appendText(QStringLiteral("* Backdrop set to %1").arg(backdropName));
}

void RoomWidget::onServerMessage(const QString &text) { appendText(text); }

bool RoomWidget::isIgnored(const QString &nick) const {
  return m_ignored.contains(nick.toLower());
}

QStringList RoomWidget::selectedTalkTos() const {
  QStringList out;
  for (QListWidgetItem *item : m_members->selectedItems()) {
    QString n = item->data(Qt::UserRole).toString();
    if (n.isEmpty() || n.compare(m_settings->nick, Qt::CaseInsensitive) == 0)
      continue;
    out.append(n);
  }
  return out;
}

QStringList RoomWidget::talkTosFor(const QString &nick) const {
  return m_userTalkTos.value(nick.toLower());
}

void RoomWidget::onTalkTo(const QString &nick, const QStringList &targets) {
  if (isIgnored(nick))
    return;
  m_userTalkTos.insert(nick.toLower(), targets);
}

void RoomWidget::onMessageEmotion(const QString &nick, const Emotion &emotion) {
  if (isIgnored(nick))
    return;
  m_userEmotions.insert(nick.toLower(), emotion);
}

void RoomWidget::onHeresInfo(const QString &nick, const QString &info) {
  if (isIgnored(nick))
    return;
  appendText(QStringLiteral("* %1's profile: %2").arg(nick, info));
}

void RoomWidget::onIdentity(const QString &nick, const QString &realName) {
  if (isIgnored(nick))
    return;
  appendText(QStringLiteral("* %1's real identity: %2").arg(nick, realName));
}

QStringList RoomWidget::selectedMembers() const { return selectedTalkTos(); }

void RoomWidget::getProfileSelected() {
  if (!m_irc || !m_irc->isConnected())
    return;
  for (const QString &n : selectedTalkTos())
    m_irc->requestProfile(n);
}

void RoomWidget::getIdentitySelected() {
  if (!m_irc || !m_irc->isConnected())
    return;
  for (const QString &n : selectedTalkTos())
    m_irc->requestIdentity(n);
}

void RoomWidget::whisperSelected() {
  const QStringList sel = selectedTalkTos();
  if (!sel.isEmpty()) {
    m_whisperTarget = sel.first();
    m_sayMode = 2;
    m_sayEdit->setFocus();
    appendText(tr("[whispering to %1]").arg(sel.join(QStringLiteral(", "))));
  }
}

void RoomWidget::ignoreSelected() {
  for (const QString &n : selectedTalkTos()) {
    const QString key = n.toLower();
    if (m_ignored.contains(key)) {
      m_ignored.remove(key);
      appendText(tr("[%1 no longer ignored]").arg(n));
    } else {
      m_ignored.insert(key);
      appendText(tr("[%1 ignored]").arg(n));
    }
  }
}

bool RoomWidget::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_comicScroll->viewport() && event &&
      event->type() == QEvent::Resize) {
    m_pageView->reflowForWidth(
        static_cast<QResizeEvent *>(event)->size().width());
  }
  return QWidget::eventFilter(watched, event);
}
