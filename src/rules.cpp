#include "rules.h"

#include <QVector>

// Port of the original text->pose rules: textpose.cpp
// GetEmotionsFromString() with the rule table from chat.rc
// (ID_RULE_SHOUT/LAUGH/HAPPY/SAD/POINTOTHER/POINTSELF/WAVE/COY;
// ANGRY/SCARED/BORED rules are empty in the original). Each match adds an
// emotion option at intensity 1.0 with a priority (strength); the body is
// chosen from the highest-priority option that has a pose
// (CAvatar::GetBodyFromEmotion(CEmotionOpts&)). Here analyze() returns the
// highest-priority match; pose fallback is in Avatar::renderForEmotion.

namespace EmotionRules {

  namespace {

    struct Match {
      float emotion;
      int strength;
    };

    // CheckForUppers(): no lowercase, more than one uppercase.
    bool checkForUppers(const QString &s) {
      int nUppers = 0;
      for (QChar c : s) {
        if (c.isLower())
          return false;
        if (c.isUpper())
          ++nUppers;
      }
      return nUppers > 1;
    }

    // CheckWord(): substring that starts and ends a word.
    bool checkWord(const QString &buff, const QString &substr) {
      int from = 0;
      while (true) {
        const int loc = buff.indexOf(substr, from);
        if (loc < 0)
          return false;
        const bool startOk = loc == 0 || buff[loc - 1].isSpace();
        const int after = loc + substr.size();
        const bool endOk = after >= buff.size() || buff[after].isSpace() ||
                           buff[after].isPunct();
        if (startOk && endOk)
          return true;
        from = loc + 1;
      }
    }

    // StartCompare2() against the start of the (lowercased) string, as the
    // original sentence-rule loop does.
    bool checkStart(const QString &lower, const QString &substr) {
      return lower.startsWith(substr) &&
             (lower.size() == substr.size() ||
              !lower[substr.size()].isLetterOrNumber());
    }

  } // namespace

  Emotion analyze(const QString &text) {
    const QString lower = text.toLower();
    QVector<Match> matches;
    auto add = [&](float emotion, int strength) {
      matches.append({emotion, strength});
    };

    // ID_RULE_SHOUT: AllCaps;9  FindString("!!!");9
    if (checkForUppers(text))
      add(emShout(), 9);
    if (text.contains(QLatin1String("!!!")))
      add(emShout(), 9);

    // ID_RULE_LAUGH: CheckWord* ROTFL/LOL;11  FindString* HEHE;11
    if (checkWord(lower, QStringLiteral("rotfl")))
      add(emLaugh(), 11);
    if (checkWord(lower, QStringLiteral("lol")))
      add(emLaugh(), 11);
    if (lower.contains(QLatin1String("hehe")))
      add(emLaugh(), 11);

    // ID_RULE_HAPPY / SAD / COY: emoticons, case-sensitive FindString
    if (text.contains(QLatin1String(":)")) ||
        text.contains(QLatin1String(":-)")))
      add(emHappy(), 10);
    if (text.contains(QLatin1String(":(")) ||
        text.contains(QLatin1String(":-(")))
      add(emSad(), 10);
    if (text.contains(QLatin1String(";-)")) ||
        text.contains(QLatin1String(";)")))
      add(emCoy(), 10);

    // ID_RULE_POINTOTHER
    if (checkStart(lower, QStringLiteral("you")))
      add(EM_POINTOTHER, 4);
    for (const char *w :
         {"are you", "will you", "did you", "aren't you", "don't you"})
      if (checkWord(lower, QString::fromLatin1(w)))
        add(EM_POINTOTHER, 8);

    // ID_RULE_POINTSELF
    if (checkStart(lower, QStringLiteral("i")))
      add(EM_POINTSELF, 3);
    for (const char *w : {"i'm", "i will", "i'll", "i am"})
      if (checkWord(lower, QString::fromLatin1(w)))
        add(EM_POINTSELF, 7);

    // ID_RULE_WAVE
    if (checkStart(lower, QStringLiteral("hi")))
      add(EM_WAVE, 2);
    if (checkStart(lower, QStringLiteral("bye")))
      add(EM_WAVE, 3);
    for (const char *w : {"hello", "welcome", "howdy"})
      if (checkStart(lower, QString::fromLatin1(w)))
        add(EM_WAVE, 5);

    if (matches.isEmpty())
      return {0.f, emNeutral()};
    Match best = matches.first();
    for (const Match &m : matches)
      if (m.strength > best.strength)
        best = m;
    return {1.0f, best.emotion};
  }

  EmotionId analyzeId(const QString &text) {
    const Emotion e = analyze(text);
    if (e.intensity == 0.f)
      return EmotionId::Neutral;
    if (e.emotion == emLaugh())
      return EmotionId::Laugh;
    if (e.emotion == emShout())
      return EmotionId::Shout;
    if (e.emotion == emHappy())
      return EmotionId::Happy;
    if (e.emotion == emSad())
      return EmotionId::Sad;
    if (e.emotion == emCoy())
      return EmotionId::Coy;
    return EmotionId::Neutral; // gestures have no EmotionId
  }

} // namespace EmotionRules
