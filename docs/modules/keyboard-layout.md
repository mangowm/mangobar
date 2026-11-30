---
title: Keyboard Layout
description: Options and usage for the Keyboard Layout module in mangobar.
---

Shows the current keyboard layout from mangowm IPC.

```jsonc
"modules-right": ["keyboardlayout"],

"keyboardlayout": {
    "format": "{}"
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | `{}` | Format; `{}` is replaced with the layout name |

## Styling

```css
#keyboardlayout {
    background: linear-gradient(to top, #bd788a, mix(#bd788a, #fbf1c7, 0.3));
    color: #1b1a1a;
}
```
