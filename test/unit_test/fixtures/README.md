# Test fixtures

## libass regression

`libass_regression.ass` is an original, synthetic subtitle written for the
xy-VSFilter regression suite. It does not contain dialogue, styles, drawings,
or effect code copied from an external subtitle.

The test loads `font1.ttf` from this directory privately and disables
system font providers. The font identifies itself as **Pixel Operator Mono**
and contains the following license metadata:

> Released by Jayvee Enaguas (HarvettFox96), licensed under Creative Commons
> Zero (CC0) 1.0.

Source: [`compare/test/font1.ttf`](https://github.com/libass/libass/blob/0.17.4/compare/test/font1.ttf)
from libass 0.17.4, copied unchanged.

`libass_regression.golden.tsv` is generated explicitly by
`scripts/Run-RegressionTests.ps1 -UpdateGolden -GoldenBaselineSha <sha>`.
Normal test and CI runs never rewrite it.

## VobSub RAR archives

Each archive stores an unchanged copy of `test/31.sub` as `31.sub`, so the RAR
test can compare the extracted bytes with that file. They were created with
WinRAR 6.20 (RAR 7.x can no longer write RAR4 archives), running from the
repository root:

```sh
rar a -ma5 -m5 -ep test/unit_test/fixtures/vobsub_rar5.rar test/31.sub
rar a -ma4 -m0 -ep -v3k -vn test/unit_test/fixtures/vobsub_volumes.rar test/31.sub  # .rar, .r00, .r01
rar a -ma5 -m5 -ep -hpxy-test test/unit_test/fixtures/vobsub_encrypted.rar test/31.sub
```

`vobsub_encrypted.rar` also encrypts its headers, so UnRAR asks for the
password while opening the archive.
