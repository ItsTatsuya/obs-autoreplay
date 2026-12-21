// Frozen reference: the 1.3.0 naming implementation (commit 9c5e22a), used as the oracle for naming_test.cpp.
// Straightforward and slow on purpose; do not optimize. Regenerate only if naming behaviour changes intentionally.
#include "naming_ref.hpp"
#include <cmath>

namespace NamingRef {

namespace {

const char *kMonths[] = {"January", "February", "March",     "April",   "May",      "June",
			 "July",    "August",   "September", "October", "November", "December"};
const char *kDays[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"}; // Qt: 1 = Monday

struct TokenInfo {
	const char *key;
	const char *title;
	bool caseOption;
};

const TokenInfo kTokens[] = {
	{"game", "Game", true},
	{"type", "Replay / Clip", true},
	{"YYYY", "Year", false},
	{"MM", "Month", false},
	{"DD", "Day", false},
	{"HH", "Hour", false},
	{"mm", "Minute", false},
	{"ss", "Second", false},
	{"YY", "Year (26)", false},
	{"MMM", "Month (Dec)", true},
	{"MMMM", "Month (December)", true},
	{"ddd", "Weekday (Sun)", true},
	{"dddd", "Weekday (Sunday)", true},
	{"hh", "Hour 12h", false},
	{"AP", "AM / PM", false},
	{"fps", "FPS", false},
	{"res", "Resolution", false},
	{"len", "Clip length", false},
};

const TokenInfo *findToken(const QString &key)
{
	for (const TokenInfo &t : kTokens)
		if (key == QLatin1String(t.key))
			return &t;
	return nullptr;
}

QString pad2(int n)
{
	return QString::number(n).rightJustified(2, '0');
}

bool isReserved(const QString &stem)
{
	static const QStringList names = {"CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6",
					  "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7",
					  "LPT8", "LPT9"};
	return names.contains(stem.toUpper());
}

bool isBadChar(QChar c, bool allowBackslash)
{
	switch (c.unicode()) {
	case '<':
	case '>':
	case ':':
	case '"':
	case '/':
	case '|':
	case '?':
	case '*':
		return true;
	case '\\':
		return !allowBackslash;
	default:
		return c.unicode() < 0x20;
	}
}

constexpr int kMaxNameLen = 200; // per file or folder name, well under MAX_PATH

QString lengthText(int sec)
{
	if (sec < 0)
		return QString();
	if (sec < 60)
		return QString("%1s").arg(sec);
	if (sec < 3600)
		return QString("%1m%2s").arg(sec / 60).arg(pad2(sec % 60));
	return QString("%1h%2m%3s").arg(sec / 3600).arg(pad2(sec / 60 % 60)).arg(pad2(sec % 60));
}

// Replaces invalid characters, caps the length, strips trailing dots/spaces and dodges reserved device names.
QString sanitize(const QString &name)
{
	QString s = name;
	for (QChar &c : s)
		if (isBadChar(c, false))
			c = '_';
	s = s.trimmed();
	if (s.size() > kMaxNameLen) {
		s.truncate(kMaxNameLen);
		if (s.back().isHighSurrogate())
			s.chop(1);
	}
	while (s.endsWith('.') || s.endsWith(' '))
		s.chop(1);
	int dot = s.indexOf('.');
	QString stem = dot < 0 ? s : s.left(dot);
	if (isReserved(stem.trimmed()))
		s.insert(stem.size(), '_');
	return s;
}

} // namespace

const QList<Preset> &presets()
{
	static const QList<Preset> p = {
		{"classic", "Game and date (default)", "", "{game} {YYYY}.{MM}.{DD} - {HH}.{mm}.{ss}"},
		{"pergame", "One folder per game", "{game}", "{game} {YYYY}.{MM}.{DD} - {HH}.{mm}.{ss}"},
		{"month", "Folder per month, then per game", "{YYYY}-{MM}\\{game:lower}",
		 "{game:lower}_{type} {YYYY}-{MM}-{DD} {HH}-{mm}-{ss}"},
		{"obs", "Same as OBS", "", "{type} {YYYY}-{MM}-{DD} {HH}-{mm}-{ss}"},
	};
	return p;
}

QList<Part> parse(const QString &pattern)
{
	QList<Part> out;
	QString lit;
	auto flush = [&] {
		if (lit.isEmpty())
			return;
		Part p;
		p.text = lit;
		out << p;
		lit.clear();
	};
	int i = 0, n = pattern.size();
	while (i < n) {
		if (pattern[i] == '{') {
			int e = pattern.indexOf('}', i + 1);
			if (e > 0) {
				QString body = pattern.mid(i + 1, e - i - 1);
				QString key = body, mod;
				int c = body.indexOf(':');
				if (c >= 0) {
					key = body.left(c);
					mod = body.mid(c + 1);
				}
				if (findToken(key) && (mod.isEmpty() || mod == "lower" || mod == "upper")) {
					flush();
					Part p;
					p.token = true;
					p.key = key;
					p.mod = mod;
					out << p;
					i = e + 1;
					continue;
				}
			}
		}
		lit += pattern[i++];
	}
	flush();
	return out;
}

QString tokenText(const QString &key, const QString &mod)
{
	return mod.isEmpty() ? "{" + key + "}" : "{" + key + ":" + mod + "}";
}

bool usesToken(const QString &pattern, const QString &key)
{
	for (const Part &p : parse(pattern))
		if (p.token && p.key == key)
			return true;
	return false;
}

bool hasCaseOption(const QString &key)
{
	const TokenInfo *t = findToken(key);
	return t && t->caseOption;
}

QStringList mainTokens()
{
	return {"game", "type", "YYYY", "MM", "DD", "HH", "mm", "ss"};
}

QStringList moreTokens()
{
	return {"YY", "MMM", "MMMM", "ddd", "dddd", "hh", "AP", "fps", "res", "len"};
}

QString tokenTitle(const QString &key)
{
	const TokenInfo *t = findToken(key);
	return t ? QString::fromLatin1(t->title) : key;
}

QString pillLabel(const QString &key, const QString &mod)
{
	QString t = key == "type" ? QString("Replay/Clip") : tokenTitle(key);
	if (mod == "lower")
		return t.toLower();
	if (mod == "upper")
		return t.toUpper();
	return t;
}

QString tokenValue(const QString &key, const QString &mod, const NameContext &ctx)
{
	const QDate d = ctx.when.date();
	const QTime t = ctx.when.time();
	QString v;
	if (key == "game")
		v = ctx.game;
	else if (key == "type")
		v = ctx.type;
	else if (key == "YYYY")
		v = QString::number(d.year());
	else if (key == "YY")
		v = pad2(d.year() % 100);
	else if (key == "MM")
		v = pad2(d.month());
	else if (key == "MMM")
		v = d.isValid() ? QString::fromLatin1(kMonths[d.month() - 1]).left(3) : QString();
	else if (key == "MMMM")
		v = d.isValid() ? QString::fromLatin1(kMonths[d.month() - 1]) : QString();
	else if (key == "DD")
		v = pad2(d.day());
	else if (key == "ddd")
		v = d.isValid() ? QString::fromLatin1(kDays[d.dayOfWeek() - 1]).left(3) : QString();
	else if (key == "dddd")
		v = d.isValid() ? QString::fromLatin1(kDays[d.dayOfWeek() - 1]) : QString();
	else if (key == "HH")
		v = pad2(t.hour());
	else if (key == "hh")
		v = pad2(t.hour() % 12 == 0 ? 12 : t.hour() % 12);
	else if (key == "mm")
		v = pad2(t.minute());
	else if (key == "ss")
		v = pad2(t.second());
	else if (key == "AP")
		v = t.hour() < 12 ? "AM" : "PM";
	else if (key == "fps") {
		if (ctx.fps > 0) {
			double r = std::round(ctx.fps);
			v = std::fabs(ctx.fps - r) < 0.005 ? QString::number((int)r) : QString::number(ctx.fps, 'f', 2);
		}
	} else if (key == "res")
		v = ctx.width > 0 && ctx.height > 0 ? QString("%1x%2").arg(ctx.width).arg(ctx.height) : QString();
	else if (key == "len")
		v = lengthText(ctx.lenSec);
	if (mod == "lower")
		v = v.toLower();
	else if (mod == "upper")
		v = v.toUpper();
	return v;
}

bool hasInvalidChars(const QString &literal, bool allowBackslash)
{
	for (QChar c : literal)
		if (isBadChar(c, allowBackslash))
			return true;
	return false;
}

Result expand(const QString &folderPattern, const QString &filePattern, const NameContext &ctx)
{
	Result r;
	// split the pattern (not the expanded values) on "\" so a game name can never create folders
	QStringList levels{QString()};
	for (const Part &p : parse(folderPattern)) {
		if (p.token) {
			levels.last() += tokenValue(p.key, p.mod, ctx);
			continue;
		}
		const QStringList bits = p.text.split('\\');
		levels.last() += bits.first();
		for (int i = 1; i < bits.size(); i++)
			levels << bits[i];
	}
	for (const QString &l : levels) {
		QString s = sanitize(l);
		if (!s.isEmpty())
			r.folders << s;
	}
	QString file;
	for (const Part &p : parse(filePattern))
		file += p.token ? tokenValue(p.key, p.mod, ctx) : p.text;
	r.file = sanitize(file);
	if (r.file.isEmpty())
		r.file = sanitize(ctx.type.isEmpty() ? QString("Replay") : ctx.type);
	return r;
}

} // namespace NamingRef
