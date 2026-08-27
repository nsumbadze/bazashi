-- SPDX-License-Identifier: GPL-3.0-or-later
--
-- Seed schema for the integration suite.
--
-- Deliberately contains one of every relation kind the v0.1 introspection code
-- claims to list, so "we support materialized views" is a tested statement
-- rather than an assumed one. Kept compatible with PostgreSQL 13.

\set ON_ERROR_STOP on

-- ---------------------------------------------------------------------------
-- Roles. read_only exists because ADR-0008 says only a role is authoritative;
-- the session-level enforcement tests compare against it.
-- ---------------------------------------------------------------------------
CREATE ROLE bazashi_readonly LOGIN PASSWORD 'bazashi_readonly';

CREATE SCHEMA app;
CREATE SCHEMA reporting;

-- --- ordinary tables, with constraints, indexes and a foreign key ----------

CREATE TABLE app.customer (
    id          bigserial PRIMARY KEY,
    email       text        NOT NULL UNIQUE,
    display_name text       NOT NULL,
    country     char(2)     NOT NULL DEFAULT 'PL',
    created_at  timestamptz NOT NULL DEFAULT now(),
    CONSTRAINT customer_email_shaped CHECK (email LIKE '%@%')
);

COMMENT ON TABLE app.customer IS 'People who have bought something.';
COMMENT ON COLUMN app.customer.country IS 'ISO 3166-1 alpha-2.';

CREATE INDEX customer_country_idx ON app.customer (country);
CREATE INDEX customer_created_at_idx ON app.customer (created_at DESC);

CREATE TABLE app.product (
    id       bigserial PRIMARY KEY,
    sku      text NOT NULL UNIQUE,
    name     text NOT NULL,
    price_cents integer NOT NULL CHECK (price_cents >= 0),
    tags     text[]  NOT NULL DEFAULT '{}',
    metadata jsonb   NOT NULL DEFAULT '{}'::jsonb
);

CREATE TABLE app."order" (
    id          bigserial PRIMARY KEY,
    customer_id bigint      NOT NULL REFERENCES app.customer (id) ON DELETE CASCADE,
    placed_at   timestamptz NOT NULL DEFAULT now(),
    total_cents integer     NOT NULL DEFAULT 0
);

CREATE INDEX order_customer_id_idx ON app."order" (customer_id);

CREATE TABLE app.order_line (
    order_id   bigint  NOT NULL REFERENCES app."order" (id) ON DELETE CASCADE,
    product_id bigint  NOT NULL REFERENCES app.product (id),
    quantity   integer NOT NULL CHECK (quantity > 0),
    PRIMARY KEY (order_id, product_id)
);

-- A table whose identifiers need quoting, so the introspection and grid code
-- is exercised against names that are not lowercase words.
CREATE TABLE app."Mixed Case Table" (
    "id"           integer PRIMARY KEY,
    "Column With Spaces" text,
    "UPPER"        boolean
);

-- --- partitioned table -----------------------------------------------------

CREATE TABLE app.event (
    id         bigint      NOT NULL,
    occurred_at timestamptz NOT NULL,
    kind       text        NOT NULL,
    payload    jsonb
) PARTITION BY RANGE (occurred_at);

CREATE TABLE app.event_2024 PARTITION OF app.event
    FOR VALUES FROM ('2024-01-01') TO ('2025-01-01');
CREATE TABLE app.event_2025 PARTITION OF app.event
    FOR VALUES FROM ('2025-01-01') TO ('2026-01-01');

-- --- view and materialized view -------------------------------------------

CREATE VIEW reporting.customer_order_count AS
    SELECT c.id, c.email, count(o.id) AS order_count
      FROM app.customer c
      LEFT JOIN app."order" o ON o.customer_id = c.id
     GROUP BY c.id, c.email;

CREATE MATERIALIZED VIEW reporting.product_revenue AS
    SELECT p.id, p.sku, coalesce(sum(l.quantity * p.price_cents), 0) AS revenue_cents
      FROM app.product p
      LEFT JOIN app.order_line l ON l.product_id = p.id
     GROUP BY p.id, p.sku;

CREATE UNIQUE INDEX product_revenue_id_idx ON reporting.product_revenue (id);

-- --- foreign table ---------------------------------------------------------
-- A loopback postgres_fdw server: the point is that a relation of kind 'f'
-- exists and is listed correctly, not that querying it is fast.

CREATE EXTENSION IF NOT EXISTS postgres_fdw;

CREATE SERVER loopback
    FOREIGN DATA WRAPPER postgres_fdw
    OPTIONS (host '127.0.0.1', port '5432', dbname 'bazashi_test');

CREATE USER MAPPING FOR CURRENT_USER
    SERVER loopback
    OPTIONS (user 'bazashi', password 'bazashi');

CREATE FOREIGN TABLE reporting.remote_customer (
    id           bigint,
    email        text,
    display_name text
) SERVER loopback OPTIONS (schema_name 'app', table_name 'customer');

-- --- data ------------------------------------------------------------------

INSERT INTO app.customer (email, display_name, country)
SELECT format('user%s@example.com', i),
       format('User %s', i),
       (ARRAY['PL','DE','GB','US'])[1 + (i % 4)]
  FROM generate_series(1, 500) AS i;

INSERT INTO app.product (sku, name, price_cents, tags, metadata)
SELECT 'SKU-' || lpad(i::text, 4, '0'),
       format('Product %s', i),
       (i * 137) % 50000,
       ARRAY['tag' || (i % 5)],
       jsonb_build_object('rank', i)
  FROM generate_series(1, 200) AS i;

INSERT INTO app."order" (customer_id, total_cents)
SELECT 1 + (i % 500), (i * 97) % 100000
  FROM generate_series(1, 2000) AS i;

INSERT INTO app.order_line (order_id, product_id, quantity)
SELECT 1 + (i % 2000), 1 + (i % 200), 1 + (i % 7)
  FROM generate_series(1, 2000) AS i
 ON CONFLICT DO NOTHING;

INSERT INTO app.event (id, occurred_at, kind, payload)
SELECT i,
       timestamptz '2024-01-01' + (i || ' hours')::interval,
       'seed',
       jsonb_build_object('i', i)
  FROM generate_series(1, 500) AS i;

REFRESH MATERIALIZED VIEW reporting.product_revenue;

-- --- values the result-decoding tests need ---------------------------------
-- NULL vs empty string, non-ASCII, supplementary-plane characters and bytea
-- all have defined behaviour in docs/03-architecture.md. This is the fixture
-- that proves it.

CREATE TABLE app.edge_case (
    id        integer PRIMARY KEY,
    label     text,
    note      text,
    blob      bytea,
    amount    numeric(12,4),
    flag      boolean
);

INSERT INTO app.edge_case (id, label, note, blob, amount, flag) VALUES
    (1, NULL,               'null label',            NULL,               NULL,        NULL),
    (2, '',                 'empty string label',    '\x'::bytea,        0.0000,      false),
    (3, 'ascii',            'plain',                 '\xdeadbeef'::bytea, 1234.5678,  true),
    (4, 'Ćwiczenie',        'latin extended',        '\x00ff'::bytea,    -0.0001,     true),
    (5, 'Привет мир',       'cyrillic BMP',          NULL,               99999999.9999, false),
    (6, '日本語のテキスト',   'CJK BMP',               NULL,               1.0,         true),
    (7, '🐘 elephant 🚀',    'supplementary plane',   NULL,               42.0,        false),
    (8, E'tab\there',       'control characters',    NULL,               7.0,         true),
    (9, E'line1\nline2',    'embedded newline',      NULL,               8.0,         false);

-- --- generator for the large-result performance fixture --------------------
-- 200k rows of ~10 columns is generated on demand rather than stored, so the
-- container starts quickly and the perf test controls its own row count.

CREATE OR REPLACE FUNCTION app.wide_rows(n integer)
RETURNS TABLE (
    id          integer,
    uuid_text   text,
    name        text,
    description text,
    amount      numeric,
    created_at  timestamptz,
    flag        boolean,
    category    text,
    score       double precision,
    payload     text
)
LANGUAGE sql STABLE AS $$
    SELECT i,
           md5(i::text) || '-' || md5((i + 1)::text),
           'name-' || i,
           'A description long enough to be representative of real row width, row ' || i,
           (i % 100000)::numeric / 100,
           timestamptz '2020-01-01' + (i || ' seconds')::interval,
           (i % 2) = 0,
           'category-' || (i % 25),
           sqrt(i::double precision),
           repeat('x', 40)
      FROM generate_series(1, n) AS i;
$$;

GRANT USAGE ON SCHEMA app, reporting TO bazashi_readonly;
GRANT SELECT ON ALL TABLES IN SCHEMA app, reporting TO bazashi_readonly;
