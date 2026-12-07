"""Minimal JSON Schema validator for the automation method descriptors (ISSUE-098).

Implements the same keyword subset as the engine (Source/GameApplication/Engine/Automation/AutomationSchema.cpp):
type, properties, required, additionalProperties, items, minItems, maxItems, enum, const,
minimum, maximum, exclusiveMinimum, exclusiveMaximum, minLength, anyOf, oneOf.
Used by the self-tests to check that results match the declared result schemas.

Python standard library only.
"""

from __future__ import annotations

import json
from typing import Any

SUPPORTED_KEYWORDS = {
    "type", "properties", "required", "additionalProperties", "items", "minItems", "maxItems", "enum", "const",
    "minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum", "minLength", "anyOf", "oneOf",
    "description", "title", "default", "examples",
}


def _type_of(value: Any) -> str:
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, int):
        return "integer"
    if isinstance(value, float):
        return "number"
    if isinstance(value, str):
        return "string"
    if value is None:
        return "null"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "object"
    return "unknown"


def _matches(type_name: str, value: Any) -> bool:
    actual = _type_of(value)
    if type_name == "number":
        return actual in ("integer", "number")
    return actual == type_name


def validate(schema: Any, value: Any, path: str = "value") -> str:
    """Return '' when value matches schema, otherwise the first violation."""
    if isinstance(schema, bool):
        return "" if schema else f"{path}: not allowed"
    if not isinstance(schema, dict):
        return ""
    expected = schema.get("type")
    if expected is not None:
        names = expected if isinstance(expected, list) else [expected]
        if not any(_matches(n, value) for n in names):
            return f"{path}: expected {' | '.join(names)}, got {_type_of(value)}"
    if "enum" in schema and value not in schema["enum"]:
        return f"{path}: must be one of {schema['enum']}"
    if "const" in schema and value != schema["const"]:
        return f"{path}: must be {json.dumps(schema['const'])}"
    if _type_of(value) in ("integer", "number"):
        if "minimum" in schema and value < schema["minimum"]:
            return f"{path}: must be >= {schema['minimum']}"
        if "maximum" in schema and value > schema["maximum"]:
            return f"{path}: must be <= {schema['maximum']}"
        if "exclusiveMinimum" in schema and not value > schema["exclusiveMinimum"]:
            return f"{path}: must be > {schema['exclusiveMinimum']}"
        if "exclusiveMaximum" in schema and not value < schema["exclusiveMaximum"]:
            return f"{path}: must be < {schema['exclusiveMaximum']}"
    if isinstance(value, str) and "minLength" in schema and len(value) < schema["minLength"]:
        return f"{path}: must not be empty"
    if isinstance(value, list):
        if "minItems" in schema and len(value) < schema["minItems"]:
            return f"{path}: needs at least {schema['minItems']} items"
        if "maxItems" in schema and len(value) > schema["maxItems"]:
            return f"{path}: allows at most {schema['maxItems']} items"
        if "items" in schema:
            for index, item in enumerate(value):
                error = validate(schema["items"], item, f"{path}[{index}]")
                if error:
                    return error
    if isinstance(value, dict):
        properties = schema.get("properties", {})
        for key in schema.get("required", []):
            if key not in value:
                return f"{path}: missing required property '{key}'"
        additional = schema.get("additionalProperties")
        for key, item in value.items():
            if key in properties:
                error = validate(properties[key], item, f"{path}.{key}")
                if error:
                    return error
            elif additional is False:
                return f"{path}: unknown property '{key}'"
            elif isinstance(additional, dict):
                error = validate(additional, item, f"{path}.{key}")
                if error:
                    return error
    if "anyOf" in schema:
        errors = [validate(option, value, path) for option in schema["anyOf"]]
        if all(errors):
            return f"{path}: does not match any allowed form ({errors[0]})"
    if "oneOf" in schema:
        errors = [validate(option, value, path) for option in schema["oneOf"]]
        matches = sum(1 for e in errors if not e)
        if matches == 0:
            return f"{path}: does not match any allowed form ({errors[0]})"
        if matches > 1:
            return f"{path}: matches more than one form"
    return ""


def unsupported_keywords(schema: Any, path: str = "schema") -> list[str]:
    """Keywords outside the supported subset (and leftover $ref), for descriptor sanity checks."""
    found: list[str] = []
    if isinstance(schema, dict):
        for key, item in schema.items():
            if key not in SUPPORTED_KEYWORDS:
                found.append(f"{path}.{key}")
            if key == "properties" and isinstance(item, dict):
                for name, sub in item.items():
                    found += unsupported_keywords(sub, f"{path}.properties.{name}")
            elif key in ("items", "additionalProperties"):
                found += unsupported_keywords(item, f"{path}.{key}")
            elif key in ("anyOf", "oneOf") and isinstance(item, list):
                for index, sub in enumerate(item):
                    found += unsupported_keywords(sub, f"{path}.{key}[{index}]")
    return found
