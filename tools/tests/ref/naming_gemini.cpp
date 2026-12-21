// Reconstruction of Gemini's naming.cpp (before the audit fixes), for naming_bench.cpp only.
#include "naming_gem.hpp"
#include <cmath>

namespace NamingGem {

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

const TokenInfo *findToken(QStringView key)
{
	switch (key.size()) {
	case 2:
		if (key == u"YY") return &kTokens[8];
		if (key == u"MM") return &kTokens[3];
		if (key == u"DD") return &kTokens[4];
		if (key == u"HH") return &kTokens[5];
		if (key == u"mm") return &kTokens[6];
		if (key == u"ss") return &kTokens[7];
		if (key == u"hh") return &kTokens[13];
		if (key == u"AP") return &kTokens[14];
		return nullptr;
	case 3:
		if (key == u"MMM") return &kTokens[9];
		if (key == u"ddd") return &kTokens[11];
		if (key == u"fps") return &kTokens[15];
		if (key == u"res") return &kTokens[16];
		if (key == u"len") return &kTokens[17];
		return nullptr;
	case 4:
		if (key == u"game") return &kTokens[0];
		if (key == u"type") return &kTokens[1];
		if (key == u"YYYY") return &kTokens[2];
		if (key == u"MMMM") return &kTokens[10];
		if (key == u"dddd") return &kTokens[12];
		return nullptr;
	default:
		return nullptr;
	}
}

inline void appendPad2(QString &out, int n)
{
	out += QChar('0' + (n / 10) % 10);
	out += QChar('0' + n % 10);
}

inline bool asciiEq3(QStringView s, char a, char b, char c)
{
	auto up = [](ushort x) { return (x >= 'a' && x <= 'z') ? (ushort)(x - 32) : x; };
	return up(s[0].unicode()) == (ushort)a && up(s[1].unicode()) == (ushort)b && up(s[2].unicode()) == (ushort)c;
}

bool isReserved(QStringView stem)
{
	while (!stem.isEmpty() && stem.front().isSpace())
		stem = stem.mid(1);
	while (!stem.isEmpty() && stem.back().isSpace())
		stem.chop(1);
	const qsizetype n = stem.size();
	if (n == 3)
		return asciiEq3(stem, 'C', 'O', 'N') || asciiEq3(stem, 'P', 'R', 'N') || asciiEq3(stem, 'A', 'U', 'X') ||
		       asciiEq3(stem, 'N', 'U', 'L');
	if (n == 4) {
		const ushort d = stem[3].unicode();
		if (d >= '1' && d <= '9')
			return asciiEq3(stem, 'C', 'O', 'M') || asciiEq3(stem, 'L', 'P', 'T');
	}
	return false;
}

inline bool isBadChar(QChar c, bool allowBackslash)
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
		return QString::number(sec) + QLatin1Char('s');
	QString o;
	o.reserve(12);
	if (sec < 3600) {
		o += QString::number(sec / 60);
		o += QLatin1Char('m');
		appendPad2(o, sec % 60);
		o += QLatin1Char('s');
		return o;
	}
	o += QString::number(sec / 3600);
	o += QLatin1Char('h');
	appendPad2(o, sec / 60 % 60);
	o += QLatin1Char('m');
	appendPad2(o, sec % 60);
	o += QLatin1Char('s');
	return o;
}

// Replaces invalid characters, caps the length, strips trailing dots/spaces and dodges reserved device names.
void sanitizeInPlace(QString &s)
{
	bool dirty = false;
	for (qsizetype i = 0, n = s.size(); i < n; i++) {
		if (isBadChar(s[i], false)) {
			if (!dirty) {
				s.detach();
				dirty = true;
			}
			s[i] = QLatin1Char('_');
		}
	}
	qsizetype start = 0, end = s.size();
	while (start < end && s[start].isSpace())
		start++;
	while (end > start && s[end - 1].isSpace())
		end--;
	if (start > 0 || end < s.size())
		s = s.mid(start, end - start);
	if (s.size() > kMaxNameLen) {
		s.truncate(kMaxNameLen);
		if (s.back().isHighSurrogate())
			s.chop(1);
	}
	while (!s.isEmpty() && (s.back() == QLatin1Char('.') || s.back().isSpace()))
		s.chop(1);
	const qsizetype dot = s.indexOf(QLatin1Char('.'));
	const QStringView stem = dot < 0 ? QStringView(s) : QStringView(s).left(dot);
	if (isReserved(stem))
		s.insert(stem.size(), QLatin1Char('_'));
}

QString sanitize(const QString &name)
{
	QString s = name;
	sanitizeInPlace(s);
	return s;
}

inline void appendTokenValue(QString &out, QStringView key, QStringView mod, const NameContext &ctx)
{
	const QDate d = ctx.when.date();
	const QTime t = ctx.when.time();
	auto applyCase = [&](QStringView sv) {
		if (mod.isEmpty()) {
			out += sv;
		} else if (mod == u"lower") {
			for (QChar c : sv)
				out += c.toLower();
		} else {
			for (QChar c : sv)
				out += c.toUpper();
		}
	};
	if (key == u"game")
		applyCase(ctx.game);
	else if (key == u"type")
		applyCase(ctx.type);
	else if (key == u"YYYY")
		out += QString::number(d.year());
	else if (key == u"YY")
		appendPad2(out, d.year() % 100);
	else if (key == u"MM")
		appendPad2(out, d.month());
	else if (key == u"MMM") {
		if (d.isValid())
			applyCase(QString::fromLatin1(kMonths[d.month() - 1], 3));
	} else if (key == u"MMMM") {
		if (d.isValid())
			applyCase(QString::fromLatin1(kMonths[d.month() - 1]));
	} else if (key == u"DD")
		appendPad2(out, d.day());
	else if (key == u"ddd") {
		if (d.isValid())
			applyCase(QString::fromLatin1(kDays[d.dayOfWeek() - 1], 3));
	} else if (key == u"dddd") {
		if (d.isValid())
			applyCase(QString::fromLatin1(kDays[d.dayOfWeek() - 1]));
	} else if (key == u"HH")
		appendPad2(out, t.hour());
	else if (key == u"hh")
		appendPad2(out, t.hour() % 12 == 0 ? 12 : t.hour() % 12);
	else if (key == u"mm")
		appendPad2(out, t.minute());
	else if (key == u"ss")
		appendPad2(out, t.second());
	else if (key == u"AP")
		out += (t.hour() < 12 ? u"AM" : u"PM");
	else if (key == u"fps") {
		if (ctx.fps > 0) {
			double r = std::round(ctx.fps);
			out += std::fabs(ctx.fps - r) < 0.005 ? QString::number((int)r) : QString::number(ctx.fps, 'f', 2);
		}
	} else if (key == u"res") {
		if (ctx.width > 0 && ctx.height > 0) {
			out += QString::number(ctx.width);
			out += QLatin1Char('x');
			out += QString::number(ctx.height);
		}
	} else if (key == u"len") {
		out += lengthText(ctx.lenSec);
	}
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
	const QStringView pv(pattern);
	const qsizetype n = pv.size();
	out.reserve(qMin<qsizetype>(n / 3 + 2, 32));
	qsizetype litStart = 0;
	auto flush = [&](qsizetype end) {
		if (end <= litStart)
			return;
		Part p;
		p.text = pattern.mid(litStart, end - litStart);
		out.append(std::move(p));
	};
	qsizetype i = 0;
	while (i < n) {
		if (pv[i] == QLatin1Char('{')) {
			const qsizetype e = pv.indexOf(QLatin1Char('}'), i + 1);
			if (e > i) {
				const QStringView body = pv.mid(i + 1, e - i - 1);
				const qsizetype c = body.indexOf(QLatin1Char(':'));
				const QStringView key = c >= 0 ? body.left(c) : body;
				const QStringView mod = c >= 0 ? body.mid(c + 1) : QStringView();
				if (findToken(key) && (mod.isEmpty() || mod == u"lower" || mod == u"upper")) {
					flush(i);
					Part p;
					p.token = true;
					p.key = key.toString();
					p.mod = mod.toString();
					out.append(std::move(p));
					i = e + 1;
					litStart = i;
					continue;
				}
			}
		}
		i++;
	}
	flush(n);
	return out;
}

QString tokenText(const QString &key, const QString &mod)
{
	return mod.isEmpty() ? "{" + key + "}" : "{" + key + ":" + mod + "}";
}

bool usesToken(const QString &pattern, const QString &key)
{
	const QStringView pv(pattern), kv(key);
	const qsizetype n = pv.size();
	qsizetype i = 0;
	while (i < n) {
		const qsizetype open = pv.indexOf(QLatin1Char('{'), i);
		if (open < 0)
			return false;
		const qsizetype close = pv.indexOf(QLatin1Char('}'), open + 1);
		if (close < 0)
			return false;
		const QStringView body = pv.mid(open + 1, close - open - 1);
		const qsizetype c = body.indexOf(QLatin1Char(':'));
		const QStringView tok = c >= 0 ? body.left(c) : body;
		if (tok == kv) {
			const QStringView mod = c >= 0 ? body.mid(c + 1) : QStringView();
			if (mod.isEmpty() || mod == u"lower" || mod == u"upper")
				return true;
		}
		const qsizetype inner = body.indexOf(QLatin1Char('{'));
		i = inner >= 0 ? (open + 1 + inner) : (close + 1);
	}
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
	QString v;
	v.reserve(32);
	appendTokenValue(v, key, mod, ctx);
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
	if (!folderPattern.isEmpty()) {
		QString cur;
		cur.reserve(64);
		auto commit = [&] {
			sanitizeInPlace(cur);
			if (!cur.isEmpty())
				r.folders.append(std::move(cur));
			cur.clear();
		};
		const QStringView pv(folderPattern);
		const qsizetype n = pv.size();
		qsizetype i = 0;
		while (i < n) {
			if (pv[i] == QLatin1Char('{')) {
				const qsizetype e = pv.indexOf(QLatin1Char('}'), i + 1);
				if (e > i) {
					const QStringView body = pv.mid(i + 1, e - i - 1);
					const qsizetype c = body.indexOf(QLatin1Char(':'));
					const QStringView key = c >= 0 ? body.left(c) : body;
					const QStringView mod = c >= 0 ? body.mid(c + 1) : QStringView();
					if (findToken(key) && (mod.isEmpty() || mod == u"lower" || mod == u"upper")) {
						appendTokenValue(cur, key, mod, ctx);
						i = e + 1;
						continue;
					}
				}
			}
			if (pv[i] == QLatin1Char('\\'))
				commit();
			else
				cur += pv[i];
			i++;
		}
		commit();
	}
	QString file;
	file.reserve(filePattern.size() + ctx.game.size() + 16);
	{
		const QStringView pv(filePattern);
		const qsizetype n = pv.size();
		qsizetype i = 0;
		while (i < n) {
			if (pv[i] == QLatin1Char('{')) {
				const qsizetype e = pv.indexOf(QLatin1Char('}'), i + 1);
				if (e > i) {
					const QStringView body = pv.mid(i + 1, e - i - 1);
					const qsizetype c = body.indexOf(QLatin1Char(':'));
					const QStringView key = c >= 0 ? body.left(c) : body;
					const QStringView mod = c >= 0 ? body.mid(c + 1) : QStringView();
					if (findToken(key) && (mod.isEmpty() || mod == u"lower" || mod == u"upper")) {
						appendTokenValue(file, key, mod, ctx);
						i = e + 1;
						continue;
					}
				}
			}
			file += pv[i++];
		}
	}
	sanitizeInPlace(file);
	if (file.isEmpty())
		file = sanitize(ctx.type.isEmpty() ? QStringLiteral("Replay") : ctx.type);
	r.file = std::move(file);
	return r;
}


} // namespace Naming
