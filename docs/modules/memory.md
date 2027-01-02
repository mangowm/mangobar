---
title: Memory
description: Options and usage for the Memory module in mangobar.
---

Shows memory usage, read from `/proc`.

```jsonc
"modules-right": ["memory"],

"memory": {
    "format": " {}%"
}
```

Memory amounts use the `unit` option and can use a printf-style floating-point
format after `:`:

```jsonc
"memory": {
    "format": "{used:0.1f} / {total:0.1f} GiB"
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | `MEM:{}%` | Display format |
| `unit` | string | `GiB` | Unit for `{used}`, `{total}` and `{avail}`: `B`, `kB`, `kiB`, `MB`, `MiB`, `GB`, `GiB`, `TB` or `TiB` |
| `interval` | int (s) | global `sys-interval` | Refresh interval override; `0`/omitted uses the global value |

## Placeholders

| Placeholder | Description |
| --- | --- |
| `{}` / `{percent}` | Memory usage percent |
| `{used}` | Used memory in the configured unit |
| `{total}` | Total memory in the configured unit |
| `{avail}` | Available memory in the configured unit |

Without a format specifier, values print at most two decimal places and omit
trailing zeroes. Add a printf-style float format after `:`, such as
`{used:0.1f}` or `{used:.2f}`, to choose the precision. Unknown unit names fall
back to `GiB`.

## Styling

```css
#mem {
    background: linear-gradient(to top, #83a598, mix(#83a598, #fbf1c7, 0.3));
    color: #1b1a1a;
}
```
