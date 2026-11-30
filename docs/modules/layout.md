---
title: Layout
description: Options and usage for the Layout module in mangobar.
---

Shows the current layout symbol from mangowm IPC.

```jsonc
"modules-left": ["layout"],

"layout": {
    "format": "{}"
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | `{}` | Format; `{}` is replaced with the layout symbol |

## Styling

```css
#layout {
    min-width: 37px;
    background: linear-gradient(to top, #bd788a, mix(#bd788a, #fbf1c7, 0.3));
    color: #111111;
}
```
