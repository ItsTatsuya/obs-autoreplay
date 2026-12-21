#include "naming.hpp"
#include <charconv>
#include <cmath>
#include <type_traits>

namespace Naming {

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

// A token key packed into an integer (up to 4 ASCII characters, 16 bits each), so lookup is one switch.
constexpr uint64_t packKey(const char *k)
{
	uint64_t c = 0;
	for (int i = 0; k[i]; i++)
		c |= uint64_t(uint8_t(k[i])) << (16 * i);
	return c;
}

const TokenInfo *findToken(QStringView key)
{
	const qsizetype n = key.size();
	if (n < 2 || n > 4)
		return nullptr;
	uint64_t c = 0;
	for (qsizetype i = 0; i < n; i++) {
		const char16_t u = key[i].unicode();
		if (u == 0 || u >= 0x80)
			return nullptr;
		c |= uint64_t(u) << (16 * i);
	}
	int idx;
	switch (c) {
	case packKey("game"): idx = 0; break;
	case packKey("type"): idx = 1; break;
	case packKey("YYYY"): idx = 2; break;
	case packKey("MM"): idx = 3; break;
	case packKey("DD"): idx = 4; break;
	case packKey("HH"): idx = 5; break;
	case packKey("mm"): idx = 6; break;
	case packKey("ss"): idx = 7; break;
	case packKey("YY"): idx = 8; break;
	case packKey("MMM"): idx = 9; break;
	case packKey("MMMM"): idx = 10; break;
	case packKey("ddd"): idx = 11; break;
	case packKey("dddd"): idx = 12; break;
	case packKey("hh"): idx = 13; break;
	case packKey("AP"): idx = 14; break;
	case packKey("fps"): idx = 15; break;
	case packKey("res"): idx = 16; break;
	case packKey("len"): idx = 17; break;
	default: return nullptr;
	}
	return &kTokens[idx];
}

// Two-digit zero padding; values outside 0..99 (an invalid date / time gives -1) keep the generic formatting.
inline void appendPad2(QString &out, int n)
{
	if (n < 0 || n > 99) {
		out += QString::number(n).rightJustified(2, QLatin1Char('0'));
		return;
	}
	const QChar buf[2] = {QChar(ushort('0' + n / 10)), QChar(ushort('0' + n % 10))};
	out.append(buf, 2);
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

inline void appendInt(QString &out, int v)
{
	char buf[16];
	const auto res = std::to_chars(buf, buf + sizeof(buf), v);
	out.append(QLatin1StringView(buf, res.ptr - buf));
}

// {len}: 45s, 3m07s, 1h02m05s; nothing when unknown
void appendLength(QString &out, int sec)
{
	if (sec < 0)
		return;
	if (sec < 60) {
		appendInt(out, sec);
		out += QLatin1Char('s');
		return;
	}
	if (sec < 3600) {
		appendInt(out, sec / 60);
		out += QLatin1Char('m');
	} else {
		appendInt(out, sec / 3600);
		out += QLatin1Char('h');
		appendPad2(out, sec / 60 % 60);
		out += QLatin1Char('m');
	}
	appendPad2(out, sec % 60);
	out += QLatin1Char('s');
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
	while (!s.isEmpty() && (s.back() == QLatin1Char('.') || s.back() == QLatin1Char(' ')))
		s.chop(1); // what Windows itself strips: trailing dots and plain spaces only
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

// Token indexes into kTokens (keep in the same order).
enum Tok { T_game, T_type, T_YYYY, T_MM, T_DD, T_HH, T_mm, T_ss, T_YY, T_MMM, T_MMMM, T_ddd, T_dddd, T_hh, T_AP, T_fps, T_res, T_len };
static_assert(sizeof(kTokens) / sizeof(kTokens[0]) == T_len + 1, "Tok must match kTokens");

enum Mod { M_none, M_lower, M_upper, M_bad };
inline Mod modOf(QStringView mod)
{
	return mod.isEmpty() ? M_none : mod == u"lower" ? M_lower : mod == u"upper" ? M_upper : M_bad;
}

// The date and time of the context, worked out once per expansion and only when a pattern needs them
// (each QDateTime::date() / time() call on a local time converts it again).
struct Clock {
	const QDateTime &when;
	bool have = false;
	QDate d;
	QTime t;
	void get()
	{
		if (!have) {
			d = when.date();
			t = when.time();
			have = true;
		}
	}
};

// Appends the raw (case-unmodified) value of token `tok`.
void appendRawValue(QString &out, int tok, const NameContext &ctx, Clock &clk)
{
	switch (tok) {
	case T_game:
		out += ctx.game;
		return;
	case T_type:
		out += ctx.type;
		return;
	case T_fps:
		if (ctx.fps > 0) {
			double r = std::round(ctx.fps);
			if (std::fabs(ctx.fps - r) < 0.005)
				appendInt(out, (int)r);
			else
				out += QString::number(ctx.fps, 'f', 2);
		}
		return;
	case T_res:
		if (ctx.width > 0 && ctx.height > 0) {
			appendInt(out, ctx.width);
			out += QLatin1Char('x');
			appendInt(out, ctx.height);
		}
		return;
	case T_len:
		appendLength(out, ctx.lenSec);
		return;
	default:
		break;
	}
	clk.get();
	const QDate &d = clk.d;
	const QTime &t = clk.t;
	switch (tok) {
	case T_YYYY:
		appendInt(out, d.year());
		break;
	case T_YY:
		appendPad2(out, d.year() % 100);
		break;
	case T_MM:
		appendPad2(out, d.month());
		break;
	case T_MMM:
		if (d.isValid())
			out += QLatin1StringView(kMonths[d.month() - 1], 3);
		break;
	case T_MMMM:
		if (d.isValid())
			out += QLatin1StringView(kMonths[d.month() - 1]);
		break;
	case T_DD:
		appendPad2(out, d.day());
		break;
	case T_ddd:
		if (d.isValid())
			out += QLatin1StringView(kDays[d.dayOfWeek() - 1], 3);
		break;
	case T_dddd:
		if (d.isValid())
			out += QLatin1StringView(kDays[d.dayOfWeek() - 1]);
		break;
	case T_HH:
		appendPad2(out, t.hour());
		break;
	case T_hh:
		appendPad2(out, t.hour() % 12 == 0 ? 12 : t.hour() % 12);
		break;
	case T_mm:
		appendPad2(out, t.minute());
		break;
	case T_ss:
		appendPad2(out, t.second());
		break;
	case T_AP:
		out += QLatin1StringView(t.hour() < 12 ? "AM" : "PM");
		break;
	}
}

// Appends a token's value with its case modifier. The parser accepts :lower / :upper on every token, so the
// modifier applies to every value ({AP:lower} -> am), with full Unicode case mapping (ß -> SS).
void appendTokenValue(QString &out, int tok, Mod mod, const NameContext &ctx, Clock &clk)
{
	const qsizetype start = out.size();
	appendRawValue(out, tok, ctx, clk);
	if (mod == M_none || out.size() == start)
		return;
	char16_t *p = reinterpret_cast<char16_t *>(out.data()) + start;
	char16_t *const end = reinterpret_cast<char16_t *>(out.data()) + out.size();
	bool ascii = true;
	for (const char16_t *q = p; q != end && ascii; ++q)
		ascii = *q < 0x80;
	if (ascii) { // in place, no allocation (the common case)
		for (; p != end; ++p)
			if (mod == M_lower ? (*p >= u'A' && *p <= u'Z') : (*p >= u'a' && *p <= u'z'))
				*p ^= 0x20;
		return;
	}
	QString tail = out.sliced(start); // full Unicode mapping can change the length (ß -> SS)
	out.truncate(start);
	out += mod == M_lower ? std::move(tail).toLower() : std::move(tail).toUpper();
}

// Walks a pattern once: lit(view) for each run of literal text, tok(index, mod) for each valid token.
// Matches parse(): an unknown or malformed "{...}" is literal text starting at its "{".
template <class Lit, class TokFn> void scanPattern(QStringView pv, Lit &&lit, TokFn &&tok)
{
	// patterns and token bodies are a few dozen characters: plain inline loops beat indexOf() calls here
	const char16_t *const s = pv.utf16();
	const qsizetype n = pv.size();
	qsizetype i = 0, litStart = 0;
	while (i < n) {
		qsizetype open = i;
		while (open < n && s[open] != u'{')
			open++;
		if (open >= n)
			break;
		qsizetype close = open + 1, colon = -1;
		while (close < n && s[close] != u'}') {
			if (colon < 0 && s[close] == u':')
				colon = close;
			close++;
		}
		if (close >= n)
			break;
		const TokenInfo *t = findToken(pv.mid(open + 1, (colon >= 0 ? colon : close) - open - 1));
		const Mod m = colon >= 0 ? modOf(pv.mid(colon + 1, close - colon - 1)) : M_none;
		if (t && m != M_bad) {
			if (open > litStart)
				lit(pv.mid(litStart, open - litStart));
			if constexpr (std::is_same_v<decltype(tok(0, M_none)), bool>) {
				if (tok(int(t - kTokens), m))
					return; // the callback asked to stop
			} else {
				tok(int(t - kTokens), m);
			}
			i = litStart = close + 1;
		} else {
			i = open + 1; // literal "{": look for the next one
		}
	}
	if (n > litStart)
		lit(pv.mid(litStart));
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
	out.reserve(8);
	scanPattern(
		pattern,
		[&](QStringView text) {
			Part p;
			p.text = text.toString();
			out.append(std::move(p));
		},
		[&](int tok, Mod m) {
			// shared copies of constant strings: no allocation per token
			static const QStringList keys = [] {
				QStringList l;
				for (const TokenInfo &t : kTokens)
					l << QString::fromLatin1(t.key);
				return l;
			}();
			static const QString lower = QStringLiteral("lower"), upper = QStringLiteral("upper");
			Part p;
			p.token = true;
			p.key = keys[tok];
			if (m != M_none)
				p.mod = m == M_lower ? lower : upper;
			out.append(std::move(p));
		});
	return out;
}

QString tokenText(const QString &key, const QString &mod)
{
	return mod.isEmpty() ? "{" + key + "}" : "{" + key + ":" + mod + "}";
}

bool usesToken(const QString &pattern, const QString &key)
{
	const TokenInfo *want = findToken(key);
	if (!want)
		return false;
	const int wantTok = int(want - kTokens);
	bool found = false;
	scanPattern(
		pattern, [](QStringView) {}, [&](int tok, Mod) { return found = tok == wantTok; });
	return found;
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
	const TokenInfo *t = findToken(key);
	const Mod m = modOf(mod);
	if (!t || m == M_bad) // only reachable with a key / modifier the parser would not produce
		return v;
	Clock clk{ctx.when};
	appendTokenValue(v, int(t - kTokens), m, ctx, clk);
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
	Clock clk{ctx.when};
	// split the pattern (not the expanded values) on "\" so a game name can never create folders
	if (!folderPattern.isEmpty()) {
		QString cur;
		cur.reserve(folderPattern.size() + ctx.game.size() + 16);
		auto commit = [&] {
			sanitizeInPlace(cur);
			if (!cur.isEmpty())
				r.folders.append(cur);
			cur.resize(0); // keeps the capacity for the next level
		};
		scanPattern(
			folderPattern,
			[&](QStringView text) {
				for (qsizetype from = 0;;) {
					const qsizetype bs = text.indexOf(QLatin1Char('\\'), from);
					if (bs < 0) {
						cur += text.mid(from);
						return;
					}
					cur += text.mid(from, bs - from);
					commit();
					from = bs + 1;
				}
			},
			[&](int tok, Mod m) { appendTokenValue(cur, tok, m, ctx, clk); });
		commit();
	}
	QString file;
	file.reserve(filePattern.size() + ctx.game.size() + 16);
	scanPattern(
		filePattern, [&](QStringView text) { file += text; },
		[&](int tok, Mod m) { appendTokenValue(file, tok, m, ctx, clk); });
	sanitizeInPlace(file);
	if (file.isEmpty())
		file = sanitize(ctx.type.isEmpty() ? QStringLiteral("Replay") : ctx.type);
	r.file = std::move(file);
	return r;
}

QString gameName(const QString &title, const QString &exe)
{
	auto clean = [](const QString &s) {
		QString o;
		o.reserve(s.size());
		for (QChar c : s) {
			const ushort u = c.unicode();
			if (u < 0x20 || u == '\\' || u == '/' || u == ':' || u == '*' || u == '?' || u == '"' || u == '<' ||
			    u == '>' || u == '|')
				continue;
			o += c;
		}
		auto trimInPlace = [](QString &t) {
			qsizetype b = 0, e = t.size();
			while (b < e && t[b].isSpace())
				b++;
			while (e > b && t[e - 1].isSpace())
				e--;
			if (b > 0 || e < t.size())
				t = t.mid(b, e - b);
		};
		trimInPlace(o);
		if (o.size() > 60) {
			qsizetype cut = 60;
			if (o[cut - 1].isHighSurrogate())
				cut--;
			o.truncate(cut);
			trimInPlace(o);
		}
		while (!o.isEmpty() && (o.back() == QLatin1Char('.') || o.back() == QLatin1Char(' ')))
			o.chop(1);
		return o;
	};
	QString n = clean(title);
	if (n.isEmpty()) {
		QString e = exe;
		if (e.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
			e.chop(4);
		n = clean(e);
	}
	if (n.isEmpty())
		n = QStringLiteral("Game");
	return n;
}

} // namespace Naming
