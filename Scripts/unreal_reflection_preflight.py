"""Conservative, source-only Unreal reflection checks; not a replacement for UHT.

Tokenizes declarations, resolves project definitions and follows local includes.
Unknown engine types, macro expansions and conditional compilation require UHT.
"""
from __future__ import annotations

from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path
import re


@dataclass(frozen=True)
class Token:
    value: str
    line: int


# Lex strings/comments as indivisible tokens so their contents cannot introduce
# reflection declarations. Keep line numbers for actual diagnostics.
LEX = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_]\w*|\s+|.', re.S)
IDENT = re.compile(r'[A-Za-z_]\w*\Z')
ANNOTATIONS = {'USTRUCT': 'struct', 'UCLASS': 'class', 'UENUM': 'enum', 'UINTERFACE': 'class'}
CONTAINERS = {'TArray', 'TSet', 'TMap'}
INVALID_WRAPPERS = {'TFunction', 'TFunctionRef', 'TSharedPtr', 'TSharedRef', 'TWeakPtr', 'TUniquePtr', 'TOptional'}


def tokenize(text):
    out = []
    line = 1
    for m in LEX.finditer(text):
        value = m.group()
        if not (value.isspace() or value.startswith(('//', '/*'))):
            out.append(Token(value, line))
        line += value.count('\n')
    # Exclude directives from declaration parsing (but not the source include graph).
    directive_lines = set()
    continued = False
    for n, s in enumerate(text.splitlines(), 1):
        if continued or s.lstrip().startswith('#'):
            directive_lines.add(n)
            continued = s.rstrip().endswith('\\')
        else:
            continued = False
    return [t for t in out if t.line not in directive_lines]


def values(tokens):
    return [t.value for t in tokens]


def close_group(tokens, start):
    pairs = {'(': ')', '<': '>', '[': ']', '{': '}'}
    stack = []
    for i in range(start, len(tokens)):
        v = tokens[i].value
        # Within a parenthesized expression, angle operators are not necessarily
        # templates. Angle nesting is considered by split_top for type lists.
        if v in ('(', '[', '{') or (v == '<' and tokens[start].value == '<'):
            stack.append(pairs[v])
        elif stack and v == stack[-1]:
            stack.pop()
            if not stack:
                return i
    return None


def split_top(tokens, delimiter=','):
    stack = []
    pairs = {'(': ')', '<': '>', '[': ']', '{': '}'}
    pieces = [[]]
    for t in tokens:
        v = t.value
        if not stack and v == delimiter:
            pieces.append([])
            continue
        if v in pairs:
            stack.append(pairs[v])
        elif stack and v == stack[-1]:
            stack.pop()
        pieces[-1].append(t)
    return pieces


def after_macro(tokens, index):
    if index + 1 >= len(tokens) or tokens[index + 1].value != '(':
        return None
    end = close_group(tokens, index + 1)
    return None if end is None else end + 1


def declaration_types(tokens, start, annotation):
    """Return only type-token spans, not names/default values/metadata."""
    if annotation == 'UFUNCTION':
        end = next((i for i in range(start, len(tokens))
                    if tokens[i].value in ('(', ';', '{')), None)
        if end is None or tokens[end].value != '(' or end <= start:
            return []
        stop = close_group(tokens, end)
        if stop is None:
            return []
        result = [tokens[start:end - 1]]
        for arg in split_top(tokens[end + 1:stop]):
            if arg and arg[0].value == 'UPARAM':
                j = after_macro(arg, 0)
                if j is not None:
                    arg = arg[j:]
            arg = split_top(arg, '=')[0]
            # Reflected declarations require a parameter name. Keep a lone
            # type token for incomplete declarations; UHT checks syntax.
            if len(arg) > 1 and IDENT.fullmatch(arg[-1].value):
                arg = arg[:-1]
            result.append(arg)
        return result
    end = next((i for i in range(start, len(tokens))
                if tokens[i].value in (';', '=', '{')), len(tokens))
    decl = tokens[start:end]
    # Handle a fixed-size C array's declarator without counting its dimension.
    if decl and decl[-1].value == ']':
        bracket = next((i for i, t in enumerate(decl) if t.value == '['), None)
        if bracket is not None:
            decl = decl[:bracket]
    return [decl[:-1]] if len(decl) > 1 else []


def definitions(tokens):
    """Index complete class/struct/enum declarations and their UHT annotation."""
    marked = {}
    for i, t in enumerate(tokens):
        if t.value in ANNOTATIONS:
            j = after_macro(tokens, i)
            if j is not None and j < len(tokens) and tokens[j].value == ANNOTATIONS[t.value]:
                marked[j] = t.value
    for i, t in enumerate(tokens):
        if t.value not in ('struct', 'class', 'enum'):
            continue
        if i and tokens[i - 1].value == 'enum':
            continue
        j = i + 1
        if j < len(tokens) and tokens[j].value in ('class', 'struct'):
            j += 1
        while j < len(tokens) and tokens[j].value.endswith('_API'):
            j += 1
        if j >= len(tokens) or not IDENT.fullmatch(tokens[j].value):
            continue
        name = tokens[j].value
        k = j + 1
        if k < len(tokens) and tokens[k].value == 'final':
            k += 1
        if k < len(tokens) and tokens[k].value == ':':
            while k < len(tokens) and tokens[k].value not in ('{', ';', '(', ')'):
                k += 1
        if k < len(tokens) and tokens[k].value == '{':
            yield name, marked.get(i), t.value


def scan(headers):
    """headers: dict of POSIX module-relative header paths -> exact source text.

    Return (confirmed errors, heuristic warnings), with source locations.
    Only diagnose non-reflection when a complete local definition is known.
    """
    errors, warnings = [], []
    lexed = {p: tokenize(s) for p, s in headers.items()}
    index = defaultdict(list)
    aliases = defaultdict(set)
    for path, tokens in lexed.items():
        for name, annotation, kind in definitions(tokens):
            index[name].append((path, annotation, kind))
        # UHT include lookup accepts module Public/Private relative paths.
        aliases[path].add(path)
        if path.startswith(('Public/', 'Private/')):
            aliases[path.split('/', 1)[1]].add(path)
        aliases[Path(path).name].add(path)
    includes = defaultdict(set)
    for path, text in headers.items():
        for inc in re.findall(r'^\s*#\s*include\s*["<]([^">]+)[">]', text, re.M):
            relative = (Path(path).parent / inc).as_posix()
            candidates = aliases.get(relative) or aliases.get(inc) or set()
            if len(candidates) == 1:
                includes[path].update(candidates)
    for path, tokens in lexed.items():
        visible = {path}
        todo = [path]
        while todo:
            for dep in includes[todo.pop()] - visible:
                visible.add(dep)
                todo.append(dep)
        for i, t in enumerate(tokens):
            if t.value not in ('UFUNCTION', 'UPROPERTY'):
                continue
            j = after_macro(tokens, i)
            if j is None:
                errors.append(f'{path}:{t.line}: unbalanced {t.value} annotation')
                continue
            for span in declaration_types(tokens, j, t.value):
                if not span:
                    continue
                prefix = f'{path}:{span[0].line}: {t.value}'
                v = values(span)
                for name in sorted(set(v)):
                    if name in INVALID_WRAPPERS:
                        # TOptional support is version/context dependent: do not
                        # classify it as a definite UHT error without the engine.
                        target = warnings if name == 'TOptional' else errors
                        target.append(f'{prefix}: unsupported or version-dependent reflected wrapper {name}')
                    records = index.get(name, [])
                    # Native I-interface declarations are paired with UINTERFACE;
                    # delegate definitions use separate macros and are not indexed.
                    if not records or name.startswith('I'):
                        continue
                    if len(records) > 1:
                        warnings.append(f'{prefix}: multiple local definitions of {name}; verify namespace and conditional UHT visibility')
                    elif all(annotation is None for _, annotation, _ in records):
                        errors.append(f'{prefix}: {name} has a complete local C++ definition but no reflected declaration ({records[0][0]})')
                    elif not any(annotation and source in visible for source, annotation, _ in records):
                        warnings.append(f'{prefix}: reflected type {name} not reachable through resolved local includes; verify UHT visibility')
                # Nested reflected containers are not supported by UHT. Track
                # nesting, rather than searching for adjacent template spellings.
                stack = []
                for k, token in enumerate(v):
                    if token == '<':
                        wrapper = v[k - 1] if k else ''
                        if wrapper in CONTAINERS and any(x in CONTAINERS for x in stack):
                            errors.append(f'{prefix}: nested reflected container {wrapper}')
                        stack.append(wrapper)
                    elif token == '>' and stack:
                        stack.pop()
    return sorted(set(errors)), sorted(set(warnings))


def scan_source(source):
    source = Path(source)
    return scan({p.relative_to(source).as_posix(): p.read_text(encoding='utf-8-sig')
                 for p in sorted(source.rglob('*.h'))})
