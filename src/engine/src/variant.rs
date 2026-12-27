//! The app speaks GLib, so commands and events cross as GVariant values. Each event becomes an `a{sv}` with every
//! array an `av`, so the app reads any event the same way, and each command arrives as an `a{sv}` that serde reads.

use glib::{Variant, VariantClass, VariantDict, VariantTy};
use serde_json::{Map, Number, Value};

pub fn to_variant(value: &Value) -> Variant {
	match value {
		Value::Null => Variant::from_none(VariantTy::VARIANT),
		Value::Bool(is_true) => Variant::from(*is_true),
		Value::Number(number) => match number.as_i64() {
			Some(integer) => Variant::from(integer),
			None => Variant::from(number.as_f64().unwrap_or(0.0)),
		},
		Value::String(string) => Variant::from(string.as_str()),
		Value::Array(items) => {
			let boxed = items.iter().map(|item| Variant::from_variant(&to_variant(item)));
			Variant::array_from_iter_with_type(VariantTy::VARIANT, boxed)
		}
		Value::Object(fields) => {
			let dict = VariantDict::new(None);
			for (key, field) in fields {
				dict.insert_value(key, &to_variant(field));
			}
			dict.end()
		}
	}
}

/// Reads any value the app sends, with a dictionary as an object and every other container as an array
pub fn from_variant(variant: &Variant) -> Value {
	match variant.classify() {
		VariantClass::Boolean => Value::from(variant.get::<bool>()),
		VariantClass::Byte => Value::from(variant.get::<u8>()),
		VariantClass::Int16 => Value::from(variant.get::<i16>()),
		VariantClass::Uint16 => Value::from(variant.get::<u16>()),
		VariantClass::Int32 => Value::from(variant.get::<i32>()),
		VariantClass::Uint32 => Value::from(variant.get::<u32>()),
		VariantClass::Int64 => Value::from(variant.get::<i64>()),
		VariantClass::Uint64 => Value::from(variant.get::<u64>()),
		VariantClass::Double => variant.get::<f64>().and_then(Number::from_f64).map_or(Value::Null, Value::Number),
		VariantClass::String | VariantClass::ObjectPath | VariantClass::Signature => Value::from(variant.str()),
		VariantClass::Variant => variant.as_variant().map_or(Value::Null, |inner| from_variant(&inner)),
		VariantClass::Maybe => variant.as_maybe().map_or(Value::Null, |inner| from_variant(&inner)),
		_ if variant.type_().is_array() && variant.type_().element().is_dict_entry() => {
			let fields = variant.iter().map(|entry| {
				let key = entry.child_value(0);
				let name = key.str().map_or_else(|| key.print(false).to_string(), str::to_owned);
				(name, from_variant(&entry.child_value(1)))
			});
			Value::Object(fields.collect::<Map<_, _>>())
		}
		_ => Value::Array(variant.iter().map(|item| from_variant(&item)).collect()),
	}
}
