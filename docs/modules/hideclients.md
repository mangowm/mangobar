---
title: Hideclients
description: Options and usage for the Hideclients module in mangobar.
---

Shows the hidden-window count for the monitor. The module hides itself while
the count is zero.

```jsonc
"modules-right": ["hideclients"],

"hideclients": {
    "format": " {}"
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | `{}` | Format; `{}` is replaced with the hidden-window count |

## Styling

```css
#hideclients {
    background: linear-gradient(to top, #504945, mix(#504945, #fbf1c7, 0.3));
    color: #ebdbb2;
}
```
