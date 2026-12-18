# JetBrainsMono Nerd Font, as Omarchy installs it

Omarchy's monospace font is JetBrainsMono Nerd Font: `install/omarchy-base.packages`
installs `ttf-jetbrains-mono-nerd-basic`, and `default/fontconfig/conf.avail/50-omarchy.conf`
maps `monospace` to it (omacom/omarchy `b67e36d6a32916c265ea60723971219ae68ceac4`).

That package (omacom/omarchy-pkgs `671fa917d903dc4832d9d42638ae031231adfd7a`,
`pkgbuilds/ttf-jetbrains-mono-nerd-basic/PKGBUILD`) installs exactly these four
files from the Nerd Fonts v3.5.1 release, and so does bazashi:

- source: <https://github.com/ryanoasis/nerd-fonts/releases/download/v3.5.1/JetBrainsMono.zip>
- sha256 of that archive: `fab782a66f7d3019da64f6572db9fc5d3a4bcb19f9fa13e2d8a62e3693d6396e`
  (the same checksum Omarchy's PKGBUILD pins)
- files: `JetBrainsMonoNerdFont-{Regular,Bold,Italic,BoldItalic}.ttf`, unmodified

Ubuntu does not package any Nerd Font patch, and without one every icon in the
interface falls back to text. They are compiled into the binary as Qt resources
and registered only when no installed Nerd Font is found, so an installed font
always wins.

## Licences

- The fonts: SIL Open Font License 1.1, no Reserved Font Name. See `OFL.txt`
  (copied from the release archive).
- The icon glyphs Nerd Fonts patches in each carry their own licence. The table
  is in `NERD-FONTS-README.md`, copied unmodified from the release archive.
  The glyphs bazashi draws come from Font Awesome (CC BY 4.0), Devicons (MIT)
  and Codicons (CC BY 4.0).
