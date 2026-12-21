// Naming tests: targeted cases plus a differential fuzz of plugin/src/naming.cpp against the frozen 1.3.0
// implementation in ref/ (the oracle). Any output difference is a failure.
#include "../../plugin/src/naming.hpp"
#include "ref/naming_ref.hpp"
#include <cstdio>
#include <random>

static int g_fails = 0, g_checks = 0;

#define CHECK_EQ(a, b, what)                                                                                     \
	do {                                                                                                     \
		g_checks++;                                                                                      \
		const auto va = (a);                                                                             \
		const auto vb = (b);                                                                             \
		if (!(va == vb)) {                                                                               \
			if (++g_fails <= 25)                                                                     \
				printf("FAIL %s\n  got:  %s\n  want: %s\n", qPrintable(QString(what)),          \
				       qPrintable(show(va)), qPrintable(show(vb)));                              \
		}                                                                                                \
	} while (0)

static QString show(const QString &s)
{
	return "\"" + s + "\"";
}
static QString show(bool b)
{
	return b ? "true" : "false";
}
static QString show(const QStringList &l)
{
	return "[" + l.join(" | ") + "]";
}

static NamingRef::NameContext toRef(const Naming::NameContext &c)
{
	NamingRef::NameContext r;
	r.game = c.game;
	r.type = c.type;
	r.when = c.when;
	r.lenSec = c.lenSec;
	r.fps = c.fps;
	r.width = c.width;
	r.height = c.height;
	return r;
}

static QString partsText(const QList<Naming::Part> &p)
{
	QString s;
	for (const auto &x : p)
		s += x.token ? "{" + x.key + "|" + x.mod + "}" : "'" + x.text + "'";
	return s;
}
static QString partsText(const QList<NamingRef::Part> &p)
{
	QString s;
	for (const auto &x : p)
		s += x.token ? "{" + x.key + "|" + x.mod + "}" : "'" + x.text + "'";
	return s;
}

static const char *kKeys[] = {"game", "type", "YYYY", "MM",  "DD",  "HH",  "mm",  "ss",  "YY",
			      "MMM",  "MMMM", "ddd",  "dddd", "hh", "AP", "fps", "res", "len"};
static const char *kMods[] = {"", "lower", "upper"};

// ---------------------------------------------------------------- 1.3.0 gameName (Controller::friendlyName)
static QString refGameName(const QString &title, const QString &exe)
{
	auto sanitize = [](const QString &s) {
		QString o;
		for (QChar c : s) {
			if (c.unicode() < 0x20 || QString("\\/:*?\"<>|").contains(c))
				continue;
			o += c;
		}
		o = o.trimmed();
		if (o.size() > 60) {
			int cut = 60;
			if (o[cut - 1].isHighSurrogate())
				cut--;
			o = o.left(cut).trimmed();
		}
		while (!o.isEmpty() && (o.endsWith('.') || o.endsWith(' ')))
			o.chop(1);
		return o;
	};
	QString n = sanitize(title);
	if (n.isEmpty()) {
		QString e = exe;
		if (e.endsWith(".exe", Qt::CaseInsensitive))
			e.chop(4);
		n = sanitize(e);
	}
	if (n.isEmpty())
		n = "Game";
	return n;
}

static void targeted()
{
	Naming::NameContext c;
	c.game = QString::fromUtf8("Straße 😀");
	c.type = "Replay";
	c.when = QDateTime(QDate(2026, 12, 21), QTime(9, 5, 7));
	c.lenSec = 3725;
	c.fps = 59.94;
	c.width = 1920;
	c.height = 1080;
	CHECK_EQ(Naming::tokenValue("AP", "lower", c), QString("am"), "{AP:lower}");
	CHECK_EQ(Naming::tokenValue("len", "upper", c), QString("1H02M05S"), "{len:upper}");
	CHECK_EQ(Naming::tokenValue("res", "upper", c), QString("1920X1080"), "{res:upper}");
	CHECK_EQ(Naming::tokenValue("game", "upper", c), QString::fromUtf8("STRASSE 😀"), "{game:upper} full Unicode");
	CHECK_EQ(Naming::tokenValue("MMMM", "lower", c), QString("december"), "{MMMM:lower}");
	CHECK_EQ(Naming::tokenValue("fps", "", c), QString("59.94"), "{fps}");
	CHECK_EQ(Naming::tokenValue("hh", "", c), QString("09"), "{hh}");
	auto r = Naming::expand("{game}\\{YYYY}-{MM}", "CON", c);
	CHECK_EQ(r.folders, (QStringList{QString::fromUtf8("Straße 😀"), "2026-12"}), "expand folders");
	CHECK_EQ(r.file, QString("CON_"), "reserved name");
	CHECK_EQ(Naming::expand("", "  lpt9.txt  ", c).file, QString("lpt9_.txt"), "reserved stem with ext");
	CHECK_EQ(Naming::expand("", "...", c).file, QString("Replay"), "empty after sanitize -> type");
	CHECK_EQ(Naming::usesToken("x{len:upper}", "len"), true, "usesToken with mod");
	CHECK_EQ(Naming::usesToken("{{len}", "len"), true, "usesToken nested brace");
	CHECK_EQ(Naming::usesToken("{len:bad}", "len"), false, "usesToken bad mod");
	CHECK_EQ(Naming::gameName("  Half-Life: Alyx. ", "hlvr.exe"), QString("Half-Life Alyx"), "gameName");
	CHECK_EQ(Naming::gameName("", "Game.EXE"), QString("Game"), "gameName from exe");
	CHECK_EQ(Naming::gameName("\\/:*?", ""), QString("Game"), "gameName fallback");
}

// ---------------------------------------------------------------- fuzz
static QString randomPattern(std::mt19937 &rng)
{
	static const char *frags[] = {
		"{game}", "{game:lower}", "{game:upper}", "{type}", "{AP:lower}", "{len:upper}", "{res:upper}", "{YYYY}",
		"{MM}", "{DD}", "{HH}", "{mm}", "{ss}", "{YY}", "{MMM:upper}", "{MMMM}", "{ddd:lower}", "{dddd}",
		"{hh}", "{AP}", "{fps}", "{res}", "{len}", "{xx}", "{", "}", ":", "\\", "\\\\", ".", " ", "  ", "CON",
		"aux", "lpt1", "com9.", "a", "Zz", "-", "_", "<", "|", "?", "*", "\"", "/", "{game", "{{MM}}",
		"{MM:bad}", "{len:}", "{:lower}", "{}", "x{y{len}z}", "\t", "\xC3\x9F", "\xF0\x9F\x98\x80",
		"\xC2\xA0", "\xE3\x80\x80", "...", ". .", "nul.txt"};
	const int n = (int)(rng() % 12);
	QString s;
	for (int i = 0; i < n; i++)
		s += QString::fromUtf8(frags[rng() % (sizeof(frags) / sizeof(*frags))]);
	return s;
}

static QString randomName(std::mt19937 &rng)
{
	static const char *names[] = {"", "  ", "Deadlock", "CON", "Straße", "\xF0\x9F\x98\x80 Game", "..",
				      "Name. ", "x\\y/z", "a:b*c?d", "\xC4\xB0stanbul", "Ǆemal", "trailing.", " lead",
				      "\xC2\xA0nbsp\xC2\xA0", "tab\there", "Ω σς ﬁ"};
	QString s = QString::fromUtf8(names[rng() % (sizeof(names) / sizeof(*names))]);
	if (rng() % 8 == 0)
		s = s.repeated(1 + rng() % 20);
	return s;
}

static void fuzz(int iters)
{
	std::mt19937 rng(12345);
	static const double fpss[] = {0, 30, 59.94, 60, 143.999, 239.76, -1};
	for (int it = 0; it < iters; it++) {
		Naming::NameContext c;
		c.game = randomName(rng);
		c.type = QString::fromUtf8(rng() % 5 == 0 ? "" : rng() % 2 ? "Replay" : "Clip");
		if (rng() % 10 != 0)
			c.when = QDateTime(QDate(1990 + rng() % 120, 1 + rng() % 12, 1 + rng() % 28),
					   QTime(rng() % 24, rng() % 60, rng() % 60));
		c.lenSec = (int)(rng() % 20000) - 2;
		c.fps = fpss[rng() % 7];
		c.width = rng() % 4 ? 1920 : 0;
		c.height = rng() % 4 ? 1080 : 0;
		const NamingRef::NameContext rc = toRef(c);

		const QString fp = randomPattern(rng), np = randomPattern(rng);
		CHECK_EQ(partsText(Naming::parse(np)), partsText(NamingRef::parse(np)), "parse " + np);
		for (const char *k : kKeys)
			CHECK_EQ(Naming::usesToken(np, k), NamingRef::usesToken(np, k), QString("usesToken %1 %2").arg(np, k));
		for (const char *k : kKeys)
			for (const char *m : kMods)
				CHECK_EQ(Naming::tokenValue(k, m, c), NamingRef::tokenValue(k, m, rc),
					 QString("tokenValue %1:%2 game=%3").arg(k, m, c.game));
		const auto a = Naming::expand(fp, np, c);
		const auto b = NamingRef::expand(fp, np, rc);
		CHECK_EQ(a.folders, b.folders, QString("expand folders fp=%1 game=%2").arg(fp, c.game));
		CHECK_EQ(a.file, b.file, QString("expand file np=%1 game=%2").arg(np, c.game));
		CHECK_EQ(Naming::hasInvalidChars(np, true), NamingRef::hasInvalidChars(np, true), "hasInvalidChars " + np);
		const QString title = randomName(rng) + (rng() % 3 ? QString() : randomPattern(rng));
		const QString exe = randomName(rng) + (rng() % 2 ? ".exe" : "");
		CHECK_EQ(Naming::gameName(title, exe), refGameName(title, exe),
			 QString("gameName title=%1 exe=%2").arg(title, exe));
	}
}

int main()
{
	targeted();
	fuzz(200000);
	printf("naming: %d checks, %d failures\n", g_checks, g_fails);
	return g_fails ? 1 : 0;
}
