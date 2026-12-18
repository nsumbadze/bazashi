# Omarchy's stock themes, as shipped by Omarchy

Every `colors.toml` here is a byte-for-byte copy. Do not edit one: a palette
called Tokyo Night that is a shade off Omarchy's Tokyo Night is worse than not
shipping it. To update them, copy the files again from a newer commit and
record that commit here.

- `*/colors.toml` except `osaka-jade/`: from
  <https://github.com/omacom/omarchy> (formerly `basecamp/omarchy`), commit
  `b67e36d6a32916c265ea60723971219ae68ceac4` (branch `quattro`, Omarchy 4),
  directory `themes/<name>/colors.toml`. Licence: MIT, see `LICENSE`.
- `osaka-jade/colors.toml`: Omarchy 4 moved Osaka Jade out of the stock set
  into <https://github.com/omacom/omarchy-osaka-jade-theme>, commit
  `bc18781cdd0102f86cbc3e82c6bd6d420c8025b9`. Licence: MIT, see
  `osaka-jade/LICENSE`. It is kept because `:osaka-jade` is a setting name
  existing workspaces already store.

Omarchy's stock `anduril-bluechip` is left out on purpose: it carries a
`hardware` file, and Omarchy itself only offers it on that machine.

Omarchy's default theme is Tokyo Night (`default/regions/global/theme` at the
same commit), which is why `ThemeManager` falls back to `tokyo-night` when no
Omarchy theme is installed.
