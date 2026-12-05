# Homebrew Formula (`seb3773/homebrew-tap`)

Copy [lz0.rb](lz0.rb) to `Formula/lz0.rb` inside a `github.com/seb3773/homebrew-tap` repository so users can install:

```bash
brew tap seb3773/tap
brew install lz0
```

When publishing a new tag `vX.Y.Z`, update `url`, `sha256` (`curl -sSL https://github.com/seb3773/lz0/archive/refs/tags/vX.Y.Z.tar.gz | sha256sum`), and the version string checked in `test do`.

