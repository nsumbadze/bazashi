# Vendored theme fixtures

`aether-colors.toml` is a copy of an Omarchy theme's colour file, taken from
`~/.config/omarchy/current/theme/colors.toml`.

It is vendored rather than read from the developer's live Omarchy installation
for two reasons: a test that depends on the machine it runs on cannot pass in
CI, and a test whose expected values change when the user switches theme is not
a test.
