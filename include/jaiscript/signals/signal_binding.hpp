#pragma once

#ifndef JAISCRIPT_SIGNALS_SIGNAL_BINDING_HPP
#define JAISCRIPT_SIGNALS_SIGNAL_BINDING_HPP

// Heavy on purpose (dynamic_binder + engine) — include from registrar .cpp files only.

#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/signals/signal.hpp>
#include <jaiscript/signals/signal_impl.hpp>

namespace jai {

	// Emission rights are granted by WHICH TYPE a member exposes: signal<Sig> is the
	// non-emittable consumer view (connect/disconnect/connected only), signal_emitter<Sig>
	// adds emit(args...) so script can fire receivers connected in C++ or script.
	template<typename Sig, typename Sync>
	struct signal_emit_binder;

	template<typename R, typename... Args, typename Sync>
	struct signal_emit_binder<R(Args...), Sync> {
		static void add_emit(dynamic_binder<signal_emitter<R(Args...), Sync>>& a_builder) {
			a_builder.method("emit", [](signal_emitter<R(Args...), Sync>& a_self, Args... a_args) {
				a_self.emit(std::forward<Args>(a_args)...);
			}, serial);   // emit runs other objects' receivers
		}
	};

	template<typename S>
	void capture_replaced_for_sandbox(S& a_signal, const std::string& a_id, detail::sandbox_signal_undo& undo) {
		const auto& st = detail::signal_state_access::state(a_signal);
		using state_type = typename std::remove_cvref_t<decltype(st)>::element_type;
		if (!st) { return; }
		undo.state = st;
		undo.id = a_id;
		undo.undo = &state_type::undo_sandbox_connect;
		std::shared_ptr<void> replaced = st->connection(a_id);
		if (!replaced) { return; }
		bool is_source = false;
		if (const script_value* cb_val = state_type::extract_sandbox_script_callback(replaced, is_source)) {
			if (detail::engine_access::sandbox_extract_weak_signal_fn(*cb_val, undo)) {
				undo.replaced_is_source = is_source;
				undo.reconnect_script = &state_type::reconnect_sandbox_script_callback;
				replaced.reset(); // drop strong ref BEFORE disconnect so ~T() fires immediately (release twin)
			}
		}
		if (replaced) { undo.replaced = std::move(replaced); }
		a_signal.disconnect(a_id);
	}

	// A view whose emitter is gone connects nothing; script hears it as the generic view's error
	template<typename S>
	void connect_from_script(S& a_signal, const std::string& a_id, const script_value& a_callback) {
		engine* eng = a_callback.payload_engine();
		if (a_callback.is_string()) { detail::require_source_receivers(eng); }
		if (!eng) { eng = a_signal.script_engine(); }
		const bool record = eng && detail::engine_access::in_sandbox(*eng);
		detail::sandbox_signal_undo undo;
		if (record) [[unlikely]] { capture_replaced_for_sandbox(a_signal, a_id, undo); }
		auto connected = a_callback.is_string() ? a_signal.connect(a_id, a_callback.as_string()) : a_signal.connect(a_id, a_callback);
		if (!connected->connected()) {
			throw runtime_error("Signal view is not backed by a live signal");
		}
		if (record && !undo.state.expired()) [[unlikely]] {
			undo.added = connected;
			detail::engine_access::sandbox_register_signal_undo(*eng, std::move(undo));
		}
	}

	template<typename S>
	void connect_source_from_script(S& a_signal, const std::string& a_id, const script_value& a_lambda) {
		engine* eng = a_lambda.payload_engine();
		if (!eng) { eng = a_signal.script_engine(); }
		const bool record = eng && detail::engine_access::in_sandbox(*eng);
		detail::sandbox_signal_undo undo;
		if (record) [[unlikely]] { capture_replaced_for_sandbox(a_signal, a_id, undo); }
		auto connected = a_signal.connect_source(a_id, a_lambda);
		if (!connected->connected()) {
			throw runtime_error("Signal view is not backed by a live signal");
		}
		if (record && !undo.state.expired()) [[unlikely]] {
			undo.added = connected;
			detail::engine_access::sandbox_register_signal_undo(*eng, std::move(undo));
		}
	}

	template<typename S>
	void disconnect_from_script(engine* eng, S& a_signal, const std::string& a_id) {
		const bool record = eng && detail::engine_access::in_sandbox(*eng);
		if (record) [[unlikely]] {
			detail::sandbox_signal_undo undo;
			capture_replaced_for_sandbox(a_signal, a_id, undo);
			if (undo.replaced || undo.replaced_fn_node) {
				detail::engine_access::sandbox_register_signal_undo(*eng, std::move(undo));
			}
			return;
		}
		a_signal.disconnect(a_id);
	}

	// Named connections are owned by the signal, so they persist for its lifetime.
	// Registers both jai::signal<Sig> (a_name) and jai::signal_emitter<Sig>
	// (a_name + "_emitter") — members are exposed as either. Sync is the emitter policy the bound types carry.
	template<typename Sig, typename Sync = signal_unsynchronized>
	void bind_signal_type(engine_ref a_engine, const std::string& a_name) {
		engine* eng = a_engine.get();
		const detail::engine_access::library_names own_names(*eng);
		if (!a_engine->is_type_registered(a_name)) {
			dynamic_binder<signal<Sig, Sync>> builder(a_engine, a_name);
			// serial: a receiver list other objects' code reads and fires
			builder.method("connect", [](signal<Sig, Sync>& a_self, const std::string& a_id, script_value a_callback) {
				connect_from_script(a_self, a_id, a_callback);
			}, serial);
			builder.method("connect_source", [](signal<Sig, Sync>& a_self, const std::string& a_id, script_value a_lambda) {
				connect_source_from_script(a_self, a_id, a_lambda);
			}, serial);
			builder.method("disconnect", [eng](signal<Sig, Sync>& a_self, const std::string& a_id) {
				disconnect_from_script(eng, a_self, a_id);
			}, serial);
			builder.method("connected", [](signal<Sig, Sync>& a_self, const std::string& a_id) {
				return a_self.connected(a_id);
			});
			builder.build();
		}
		const std::string emitter_name = a_name + "_emitter";
		if (!a_engine->is_type_registered(emitter_name)) {
			dynamic_binder<signal_emitter<Sig, Sync>> builder(a_engine, emitter_name);
			builder.method("connect", [](signal_emitter<Sig, Sync>& a_self, const std::string& a_id, script_value a_callback) {
				connect_from_script(a_self, a_id, a_callback);
			}, serial);
			builder.method("connect_source", [](signal_emitter<Sig, Sync>& a_self, const std::string& a_id, script_value a_lambda) {
				connect_source_from_script(a_self, a_id, a_lambda);
			}, serial);
			builder.method("disconnect", [eng](signal_emitter<Sig, Sync>& a_self, const std::string& a_id) {
				disconnect_from_script(eng, a_self, a_id);
			}, serial);
			builder.method("connected", [](signal_emitter<Sig, Sync>& a_self, const std::string& a_id) {
				return a_self.connected(a_id);
			});
			signal_emit_binder<Sig, Sync>::add_emit(builder);
			builder.build();
		}
	}

} // namespace jai

#endif // JAISCRIPT_SIGNALS_SIGNAL_BINDING_HPP
