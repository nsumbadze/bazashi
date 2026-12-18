// SPDX-License-Identifier: GPL-3.0-or-later
//
// Assembling a CREATE script from the catalog's fragments.
//
// The fragments themselves -- types, expressions, constraint and index
// definitions, quoted names -- come from the server and are checked against a
// real one in tests/integration/tst_tableddl. What is tested here is the part
// that is ours: which pieces go where, which are left out, and that nothing
// the server quoted is quoted again.

#include <QTest>

#include "core/sql/TableDdl.h"

using namespace bazashi::core::sql;

namespace {

DdlColumn column(const QString& name, const QString& type) {
    DdlColumn out;
    out.name = name;
    out.type = type;
    return out;
}

TableDefinition table(const QString& name = QStringLiteral("public.t")) {
    TableDefinition out;
    out.kind = QChar(u'r');
    out.name = name;
    return out;
}

} // namespace

class TestTableDdl : public QObject {
    Q_OBJECT

private slots:
    void aPlainTableHasItsColumnsInOrder();
    void namesTheServerQuotedAreNotQuotedAgain();
    void defaultsCollationsAndNotNullFollowTheType();
    void aGeneratedColumnSaysStoredOrVirtual();
    void identityColumnsSayAlwaysOrByDefault();
    void severalConstraintsFollowTheColumnsInOrder();
    void noIndexesMeansNoIndexSection();
    void indexesFollowTheTableWithTerminators();
    void commentsComeLastAndNameTheirColumn();
    void aViewIsCreatedAsAView();
    void aMaterializedViewIsCommentedAsOne();
    void partitionedAndInheritingTablesSaySo();
    void aPartitionNamesItsParentAndBound();
    void inheritedColumnsBelongToTheParent();
    void aTableWithNoColumnsIsStillATable();
    void anUnloggedTableStaysUnlogged();
    void aForeignTableIsRefusedNotGuessed();
    void theCatalogDocumentIsRead();
    void aBrokenDocumentIsRefused();
};

void TestTableDdl::aPlainTableHasItsColumnsInOrder() {
    TableDefinition t = table();
    t.columns = {column(QStringLiteral("id"), QStringLiteral("integer")),
                 column(QStringLiteral("name"), QStringLiteral("text"))};

    const DdlScript script = createScript(t);
    QVERIFY(script.isUsable());
    QCOMPARE(script.text,
             QStringLiteral("CREATE TABLE public.t (\n"
                            "    id integer,\n"
                            "    name text\n"
                            ");\n"));
}

void TestTableDdl::namesTheServerQuotedAreNotQuotedAgain() {
    TableDefinition t = table(QStringLiteral("\"My Schema\".\"Order Items\""));
    DdlColumn select = column(QStringLiteral("\"select\""), QStringLiteral("text"));
    select.comment = QStringLiteral("'it''s reserved'");
    t.columns = {select};
    t.constraints = {DdlConstraint{.name = QStringLiteral("\"Key\""),
                                   .type = QChar(u'u'),
                                   .definition = QStringLiteral("UNIQUE (\"select\")")}};

    const QString text = createScript(t).text;
    QVERIFY2(text.startsWith(QStringLiteral("CREATE TABLE \"My Schema\".\"Order Items\" (\n")),
             qPrintable(text));
    QVERIFY(text.contains(QStringLiteral("\n    \"select\" text,\n")));
    QVERIFY(text.contains(QStringLiteral("CONSTRAINT \"Key\" UNIQUE (\"select\")")));
    QVERIFY(text.contains(QStringLiteral(
        "COMMENT ON COLUMN \"My Schema\".\"Order Items\".\"select\" IS 'it''s reserved';")));
    QVERIFY2(!text.contains(QStringLiteral("\"\"")), qPrintable(text));
}

void TestTableDdl::defaultsCollationsAndNotNullFollowTheType() {
    TableDefinition t = table();
    DdlColumn code = column(QStringLiteral("code"), QStringLiteral("text"));
    code.collation = QStringLiteral("pg_catalog.\"C\"");
    code.defaultExpression = QStringLiteral("'x'::text");
    code.notNull = true;
    t.columns = {code};

    QVERIFY(createScript(t).text.contains(
        QStringLiteral("    code text COLLATE pg_catalog.\"C\" DEFAULT 'x'::text NOT NULL\n")));
}

void TestTableDdl::aGeneratedColumnSaysStoredOrVirtual() {
    TableDefinition t = table();
    DdlColumn stored = column(QStringLiteral("total"), QStringLiteral("numeric"));
    stored.generated = QChar(u's');
    stored.defaultExpression = QStringLiteral("(price * quantity)");
    DdlColumn virtualColumn = column(QStringLiteral("half"), QStringLiteral("numeric"));
    virtualColumn.generated = QChar(u'v');
    virtualColumn.defaultExpression = QStringLiteral("(price / 2)");
    t.columns = {stored, virtualColumn};

    const QString text = createScript(t).text;
    QVERIFY2(text.contains(
                 QStringLiteral("total numeric GENERATED ALWAYS AS ((price * quantity)) STORED")),
             qPrintable(text));
    QVERIFY(
        text.contains(QStringLiteral("half numeric GENERATED ALWAYS AS ((price / 2)) VIRTUAL")));
    // The expression is the generation, not a default as well.
    QVERIFY(!text.contains(QStringLiteral("DEFAULT")));
}

void TestTableDdl::identityColumnsSayAlwaysOrByDefault() {
    TableDefinition t = table();
    DdlColumn always = column(QStringLiteral("id"), QStringLiteral("bigint"));
    always.identity = QChar(u'a');
    always.notNull = true;
    DdlColumn byDefault = column(QStringLiteral("seq"), QStringLiteral("integer"));
    byDefault.identity = QChar(u'd');
    byDefault.notNull = true;
    t.columns = {always, byDefault};

    const QString text = createScript(t).text;
    QVERIFY(text.contains(QStringLiteral("id bigint GENERATED ALWAYS AS IDENTITY NOT NULL")));
    QVERIFY(text.contains(QStringLiteral("seq integer GENERATED BY DEFAULT AS IDENTITY NOT NULL")));
}

void TestTableDdl::severalConstraintsFollowTheColumnsInOrder() {
    TableDefinition t = table();
    t.columns = {column(QStringLiteral("id"), QStringLiteral("integer")),
                 column(QStringLiteral("parent"), QStringLiteral("integer"))};
    t.constraints = {
        DdlConstraint{.name = QStringLiteral("t_pkey"),
                      .type = QChar(u'p'),
                      .definition = QStringLiteral("PRIMARY KEY (id)")},
        DdlConstraint{.name = QStringLiteral("positive"),
                      .type = QChar(u'c'),
                      .definition = QStringLiteral("CHECK ((id > 0))")},
        DdlConstraint{.name = QStringLiteral("t_parent_fkey"),
                      .type = QChar(u'f'),
                      .definition = QStringLiteral("FOREIGN KEY (parent) REFERENCES public.p(id)")},
    };

    QCOMPARE(createScript(t).text,
             QStringLiteral("CREATE TABLE public.t (\n"
                            "    id integer,\n"
                            "    parent integer,\n"
                            "    CONSTRAINT t_pkey PRIMARY KEY (id),\n"
                            "    CONSTRAINT positive CHECK ((id > 0)),\n"
                            "    CONSTRAINT t_parent_fkey FOREIGN KEY (parent) "
                            "REFERENCES public.p(id)\n"
                            ");\n"));
}

void TestTableDdl::noIndexesMeansNoIndexSection() {
    TableDefinition t = table();
    t.columns = {column(QStringLiteral("id"), QStringLiteral("integer"))};
    const QString text = createScript(t).text;
    QVERIFY(!text.contains(QStringLiteral("INDEX")));
    QVERIFY(!text.contains(QStringLiteral("COMMENT")));
    QVERIFY(text.endsWith(QStringLiteral(");\n")));
}

void TestTableDdl::indexesFollowTheTableWithTerminators() {
    TableDefinition t = table();
    t.columns = {column(QStringLiteral("id"), QStringLiteral("integer"))};
    t.indexes = {QStringLiteral("CREATE INDEX a ON public.t USING btree (id)"),
                 QStringLiteral("CREATE INDEX b ON public.t USING btree (id DESC)")};

    QCOMPARE(createScript(t).text,
             QStringLiteral("CREATE TABLE public.t (\n"
                            "    id integer\n"
                            ");\n"
                            "\n"
                            "CREATE INDEX a ON public.t USING btree (id);\n"
                            "CREATE INDEX b ON public.t USING btree (id DESC);\n"));
}

void TestTableDdl::commentsComeLastAndNameTheirColumn() {
    TableDefinition t = table();
    DdlColumn id = column(QStringLiteral("id"), QStringLiteral("integer"));
    id.comment = QStringLiteral("'the key'");
    t.columns = {id, column(QStringLiteral("plain"), QStringLiteral("text"))};
    t.comment = QStringLiteral("E'a\\\\b'");
    t.indexes = {QStringLiteral("CREATE INDEX a ON public.t USING btree (id)")};

    const QString text = createScript(t).text;
    QVERIFY2(text.endsWith(QStringLiteral("\n"
                                          "COMMENT ON TABLE public.t IS E'a\\\\b';\n"
                                          "COMMENT ON COLUMN public.t.id IS 'the key';\n")),
             qPrintable(text));
    QVERIFY(text.indexOf(QStringLiteral("CREATE INDEX")) < text.indexOf(QStringLiteral("COMMENT")));
    QVERIFY(!text.contains(QStringLiteral("public.t.plain")));
}

void TestTableDdl::aViewIsCreatedAsAView() {
    TableDefinition t = table(QStringLiteral("public.v"));
    t.kind = QChar(u'v');
    t.viewDefinition = QStringLiteral(" SELECT t.id\n   FROM t;");
    t.columns = {column(QStringLiteral("id"), QStringLiteral("integer"))};
    t.comment = QStringLiteral("'a view'");

    const DdlScript script = createScript(t);
    QVERIFY(script.isUsable());
    QCOMPARE(script.text,
             QStringLiteral("CREATE VIEW public.v AS\n"
                            "SELECT t.id\n   FROM t;\n"
                            "\n"
                            "COMMENT ON VIEW public.v IS 'a view';\n"));
}

void TestTableDdl::aMaterializedViewIsCommentedAsOne() {
    TableDefinition t = table(QStringLiteral("public.m"));
    t.kind = QChar(u'm');
    t.viewDefinition = QStringLiteral(" SELECT 1 AS one;");
    t.comment = QStringLiteral("'cached'");
    t.indexes = {QStringLiteral("CREATE INDEX m_one ON public.m USING btree (one)")};

    const QString text = createScript(t).text;
    QVERIFY(text.startsWith(
        QStringLiteral("CREATE MATERIALIZED VIEW public.m AS\nSELECT 1 AS one;\n")));
    QVERIFY(text.contains(QStringLiteral("CREATE INDEX m_one ON public.m USING btree (one);")));
    QVERIFY(text.contains(QStringLiteral("COMMENT ON MATERIALIZED VIEW public.m IS 'cached';")));
}

void TestTableDdl::partitionedAndInheritingTablesSaySo() {
    TableDefinition t = table();
    t.kind = QChar(u'p');
    t.columns = {column(QStringLiteral("at"), QStringLiteral("date"))};
    t.partitionKey = QStringLiteral("RANGE (at)");
    t.inherits = {QStringLiteral("public.a"), QStringLiteral("public.b")};

    QCOMPARE(createScript(t).text,
             QStringLiteral("CREATE TABLE public.t (\n"
                            "    at date\n"
                            ")\n"
                            "INHERITS (public.a, public.b)\n"
                            "PARTITION BY RANGE (at);\n"));
}

void TestTableDdl::aPartitionNamesItsParentAndBound() {
    TableDefinition t = table(QStringLiteral("public.t_2026"));
    DdlColumn inherited = column(QStringLiteral("at"), QStringLiteral("date"));
    inherited.isLocal = false;
    t.columns = {inherited};
    t.partitionOf = QStringLiteral("public.t");
    t.partitionBound = QStringLiteral("FOR VALUES FROM ('2026-01-01') TO ('2027-01-01')");

    QCOMPARE(createScript(t).text,
             QStringLiteral("CREATE TABLE public.t_2026 PARTITION OF public.t "
                            "FOR VALUES FROM ('2026-01-01') TO ('2027-01-01');\n"));
}

void TestTableDdl::inheritedColumnsBelongToTheParent() {
    TableDefinition t = table();
    DdlColumn inherited = column(QStringLiteral("id"), QStringLiteral("integer"));
    inherited.isLocal = false;
    inherited.comment = QStringLiteral("'the parent''s'");
    t.columns = {inherited, column(QStringLiteral("extra"), QStringLiteral("text"))};
    t.inherits = {QStringLiteral("public.parent")};

    const QString text = createScript(t).text;
    QVERIFY(!text.contains(QStringLiteral("id integer")));
    QVERIFY(text.contains(QStringLiteral("    extra text\n")));
    QVERIFY(!text.contains(QStringLiteral("COMMENT")));
}

void TestTableDdl::aTableWithNoColumnsIsStillATable() {
    QCOMPARE(createScript(table()).text, QStringLiteral("CREATE TABLE public.t (\n);\n"));
}

void TestTableDdl::anUnloggedTableStaysUnlogged() {
    TableDefinition t = table();
    t.persistence = QChar(u'u');
    QVERIFY(createScript(t).text.startsWith(QStringLiteral("CREATE UNLOGGED TABLE public.t")));
}

void TestTableDdl::aForeignTableIsRefusedNotGuessed() {
    TableDefinition t = table();
    t.kind = QChar(u'f');
    t.columns = {column(QStringLiteral("id"), QStringLiteral("integer"))};
    const DdlScript script = createScript(t);
    QVERIFY(!script.isUsable());
    QVERIFY(script.text.isEmpty());
    QVERIFY(script.problem.contains(QStringLiteral("foreign table")));
}

void TestTableDdl::theCatalogDocumentIsRead() {
    const QByteArray json = R"JSON({
        "kind": "r", "persistence": "p", "name": "app.\"Order Items\"",
        "partition_key": null, "partition_of": null, "partition_bound": null,
        "inherits": [], "view_definition": null, "comment": "'lines'",
        "columns": [
            {"name": "id", "type": "bigint", "collation": null, "default": null,
             "not_null": true, "identity": "a", "generated": "", "local": true, "comment": null},
            {"name": "total", "type": "numeric", "collation": null, "default": "(a * b)",
             "not_null": false, "identity": "", "generated": "s", "local": true, "comment": "'sum'"}
        ],
        "constraints": [{"name": "k", "type": "p", "definition": "PRIMARY KEY (id)"}],
        "indexes": ["CREATE INDEX i ON app.\"Order Items\" USING btree (total)"]
    })JSON";

    QString problem;
    const std::optional<TableDefinition> t = parseTableDefinition(json, &problem);
    QVERIFY2(t.has_value(), qPrintable(problem));
    QCOMPARE(t->name, QStringLiteral("app.\"Order Items\""));
    QCOMPARE(t->columns.size(), 2);
    QCOMPARE(t->columns.at(0).identity, QChar(u'a'));
    QVERIFY(t->columns.at(0).generated.isNull());
    QCOMPARE(t->columns.at(1).generated, QChar(u's'));
    QCOMPARE(t->columns.at(1).comment, QStringLiteral("'sum'"));
    QVERIFY(t->partitionOf.isEmpty());
    QCOMPARE(t->constraints.size(), 1);
    QCOMPARE(t->indexes.size(), 1);

    const DdlScript script = createScript(*t);
    QVERIFY(script.text.startsWith(QStringLiteral("CREATE TABLE app.\"Order Items\" (\n")));
}

void TestTableDdl::aBrokenDocumentIsRefused() {
    QString problem;
    QVERIFY(!parseTableDefinition("not json", &problem).has_value());
    QVERIFY(!problem.isEmpty());

    // No columns key is a broken query, not a table without columns.
    problem.clear();
    QVERIFY(!parseTableDefinition(R"JSON({"kind": "r", "name": "t", "constraints": [],
                                          "indexes": []})JSON",
                                  &problem)
                 .has_value());
    QVERIFY(problem.contains(QStringLiteral("columns")));
}

QTEST_GUILESS_MAIN(TestTableDdl)
#include "tst_tableddl.moc"
