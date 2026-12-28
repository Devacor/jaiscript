#pragma once
#include <jaiscript/replication/fields.hpp>
#include <jaiscript/detail/static_type_name.hpp>
#include <variant>
#include <tuple>
#include <random>
#include <algorithm>
#include <exception>
#include <set>

namespace jai::replication {

using object_id = std::int64_t;
using field_values = std::map<std::string,std::string>;

struct record {
    object_id id = 0;
    std::string type;
    bool removed = false;
    field_values values;
    template<class A> void serialize(A& ar) {
        ar("id",id); ar("type",type); ar("removed",removed); ar("values",values);
    }
};
enum class apply_result { applied, stale, gap, wrong_world };
inline constexpr std::uint32_t protocol_version = 2;
struct packet {
    std::uint32_t version = protocol_version;
    std::uint64_t world_id = 0;
    std::uint64_t base_revision = 0;
    std::uint64_t revision = 0;
    std::uint64_t correction_revision = 0;
    std::uint64_t restored_tick = 0;
    bool full = false;
    std::vector<record> records;
    template<class A> void serialize(A& ar) {
        ar("version",version); ar("world",world_id); ar("base",base_revision); ar("revision",revision);
        ar("correction",correction_revision); ar("tick",restored_tick);
        ar("full",full); ar("records",records);
    }
};

template<class T>
class object {
    object_id key_;
    std::shared_ptr<T> state_;
    bool removed_ = false;
public:
    object(object_id key, std::shared_ptr<T> state) : key_(key), state_(std::move(state)) {}
    object_id id() const { return key_; }
    const std::shared_ptr<T>& self() const { return state_; }
    bool destroyed() const { return removed_; }
    void destroy() { removed_ = true; }
};

namespace detail {
    struct image {
        std::string type;
        bool removed;
        std::uint64_t revision;
        std::map<std::string,saved> values;
    };
    using image_ptr = std::shared_ptr<const image>;
    struct baseline {
        std::uint64_t world = 0, revision = 0;
        std::map<object_id,image_ptr> values;
        object_id through = 0;
        std::uint64_t generation = 0;
    };
}

class stream {
    template<class...> friend class pool;
    std::shared_ptr<detail::baseline> state_ = std::make_shared<detail::baseline>();
public:
    std::uint64_t revision() const { return state_->revision; }
    stream() = default;
    stream(const stream&) = delete;
    stream& operator=(const stream&) = delete;
    stream(stream&&) = default;
    stream& operator=(stream&&) = default;
};

class prepared {
    template<class...> friend class pool;
    std::shared_ptr<detail::baseline> target_;
    detail::baseline next_;
    std::string bytes_;
    bool correction_ = false;
    std::uint64_t revision_ = 0;
public:
    bool correction() const { return correction_; }
    std::uint64_t revision() const { return revision_; }
    prepared() = default;
    prepared(prepared&&) = default;
    bool empty() const { return bytes_.empty(); }
    const std::string& bytes() const { return bytes_; }
    void commit() {
        if (!target_ || target_->generation != next_.generation) throw std::logic_error("Stale replication commit");
        if (empty()) { target_.reset(); return; }
        ++next_.generation;
        *target_ = std::move(next_);
        target_.reset();
    }
};

template<class... Types>
class pool {
    template<class T> using handle = std::shared_ptr<object<T>>;
    template<class T> struct handlers {
        std::function<void(handle<T>)> spawn, update, destroy;
    };
    using item = std::variant<handle<Types>...>;
    std::map<object_id,item> items_;
    std::tuple<handlers<Types>...> hooks_;
    object_id last_ = 0;
    stream default_stream_;
    std::tuple<detail::layout<Types>...> layouts_;
    std::weak_ptr<engine> layout_engine_;
    std::uint64_t layout_epoch_ = 0, publication_id_ = 0;
    bool applying_ = false;

    void check_layouts(engine& e) {
        auto epoch=jai::detail::engine_access::class_definition_epoch(e);
        if (layout_engine_.lock().get()!=&e || layout_epoch_!=epoch) {
            layouts_={};
            layout_engine_=e.weak_from_this();
            layout_epoch_=epoch;
        }
    }
    template<class T>
    const detail::layout<T>& layout_for(engine& e) {
        auto& info=std::get<detail::layout<T>>(layouts_);
        if (info.fields.empty()) info.build(e,type_name<T>(e));
        return info;
    }
    std::set<std::weak_ptr<detail::baseline>,std::owner_less<>> streams_;
    object_id published_last_ = 0;
    std::uint64_t pending_tick_ = 0;
    std::uint64_t world_ = 0, revision_ = 0, correction_ = 0, tick_ = 0;
    bool correcting_ = false;
    std::map<object_id,detail::image_ptr> observed_;

    template<class T>
    static std::string type_name(engine& e) {
        if (auto cls=jai::detail::engine_access::get_class_definition_by_type(e,typeid(T))) return cls->get_name();
        constexpr auto name = jai::detail::declared_or_derived_type_name<T>();
        if constexpr (name.empty()) throw std::logic_error("Bind the replicated type under a stable name");
        return std::string(name);
    }
    template<class T>
    detail::image_ptr capture(engine& e,const handle<T>& p,const detail::image_ptr& old,std::uint64_t stamp) {
        const auto& layout=layout_for<T>(e);
        const auto& fields=layout.fields;
        const auto& name=layout.name;
        std::shared_ptr<detail::image> changed;
        if (!old || old->type!=name || old->removed!=p->destroyed() || fields.size()!=old->values.size()) {
            changed=std::make_shared<detail::image>();
            changed->type=name;
            changed->removed=p->destroyed();
        }
        for (const auto& [key,b] : fields) {
            detail::saved previous;
            if (old) {
                auto pos=old->values.find(key);
                if (pos!=old->values.end()) previous=pos->second;
            }
            auto value=b.route->capture(e,b.resolve(*p->self(),key),previous,stamp);
            if (!changed && previous!=value) changed=std::make_shared<detail::image>(*old);
            if (changed) changed->values[key]=std::move(value);
        }
        if (changed) changed->revision=stamp;
        return changed ? detail::image_ptr(std::move(changed)) : old;
    }
    void capture_world(engine& e) {
        if (applying_) throw std::logic_error("Cannot publish while applying replication");
        check_layouts(e);
        if (e.rolling_back()) throw std::logic_error("Publish replication after rollback completes");
        if (!world_) {
            std::random_device random;
            do { world_=(std::uint64_t(random())<<32) | random(); } while (!world_);
        }
        if (revision_==UINT64_MAX) throw std::overflow_error("Replication revision exhausted");
        const auto stamp=revision_+1;
        bool changed=correcting_ || !revision_;
        std::map<object_id,detail::image_ptr> next;
        for (const auto& [id,v] : items_) {
            auto it=observed_.find(id);
            detail::image_ptr old=it==observed_.end() ? nullptr : it->second;
            auto current=std::visit([&](const auto& h){return capture(e,h,old,stamp);},v);
            changed |= old!=current;
            next.emplace(id,std::move(current));
        }
        observed_.swap(next);
        published_last_=last_;
        ++publication_id_;
        std::erase_if(streams_,[](const auto& weak){return weak.expired();});
        if (changed) revision_=stamp;
        if (correcting_) {
            correction_=revision_;
            tick_=pending_tick_;
            correcting_=false;
        }
    }
    static item make(engine& e,const record& r) {
        item result;
        if (!((r.type==type_name<Types>(e) ? (result=std::make_shared<object<Types>>(r.id,std::make_shared<Types>()),true) : false) || ...))
            throw std::runtime_error("Unknown replica type: "+r.type);
        return result;
    }
    template<class T>
    void dispatch(handle<T> value,bool created,bool removed,std::exception_ptr& first) {
        auto& h=std::get<handlers<T>>(hooks_);
        const auto call=[&](const auto& hook) {
            try { if (hook) hook(value); }
            catch (...) { if (!first) first=std::current_exception(); }
        };
        if (created) call(h.spawn);
        if (removed) call(h.destroy);
        else if (!created) call(h.update);
    }
public:
    explicit pool(std::uint64_t world=0) : world_(world) {}
    std::uint64_t revision() const { return revision_; }
    std::uint64_t world_id() const { return world_; }
    std::uint64_t restored_tick() const { return tick_; }
    std::uint64_t correction_revision() const { return correction_; }
    void mark_correction(std::uint64_t restored_tick) { correcting_=true; pending_tick_=restored_tick; }
    std::uint64_t field_revision(object_id id,const std::string& name) const {
        return observed_.at(id)->values.at(name)->revision;
    }
    std::uint64_t object_revision(object_id id) const { return observed_.at(id)->revision; }

    template<class T,class F> void on_spawn(F f) { std::get<handlers<T>>(hooks_).spawn=std::move(f); }
    template<class T,class F> void on_update(F f) { std::get<handlers<T>>(hooks_).update=std::move(f); }
    template<class T,class F> void on_destroy(F f) { std::get<handlers<T>>(hooks_).destroy=std::move(f); }

    template<class T,class U> requires (!std::is_same_v<T,U> && std::is_base_of_v<T,U>)
    handle<T> spawn(std::shared_ptr<U>) {
        throw std::invalid_argument("Replica must be spawned under its concrete type");
    }
    template<class T> handle<T> spawn(std::shared_ptr<T> value) {
        if (!value || last_==INT64_MAX) throw std::logic_error("Invalid replica spawn");
        if (typeid(*value)!=typeid(T)) throw std::invalid_argument("Replica must be spawned under its concrete type");
        auto p=std::make_shared<object<T>>(++last_,std::move(value));
        items_.emplace(last_,p);
        auto& hook=std::get<handlers<T>>(hooks_).spawn;
        if (hook) hook(p);
        return p;
    }
    template<class T> handle<T> find(object_id id) const {
        auto it=items_.find(id);
        if (it==items_.end()) return {};
        auto p=std::get_if<handle<T>>(&it->second);
        return p ? *p : nullptr;
    }
    class publication {
        friend class pool;
        pool& source_;
        engine& engine_;
        std::uint64_t token_;
        publication(pool& src, engine& e) : source_(src), engine_(e), token_(src.publication_id_) {}
        prepared prepare(stream& out,bool full) const {
            if (token_!=source_.publication_id_) throw std::logic_error("Expired replication publication");
            return source_.prepare_published(engine_,out,full);
        }
    public:
        prepared prepare_delta(stream& out) const { return prepare(out,false); }
        prepared prepare_full(stream& out) const { return prepare(out,true); }
        prepared prepare_delta() const { return prepare_delta(source_.default_stream_); }
        prepared prepare_full() const { return prepare_full(source_.default_stream_); }
    };
    [[nodiscard]] publication publish(engine& e) {
        capture_world(e);
        return publication(*this,e);
    }
    prepared prepare(engine& e,stream& out,bool full) {
        auto frame=publish(e);
        return full ? frame.prepare_full(out) : frame.prepare_delta(out);
    }
private:
    prepared prepare_published(engine& e,stream& out,bool full) {
        prepared p;
        p.target_=out.state_;
        if (!p.target_) throw std::logic_error("Moved replication stream");
        const auto& base=*p.target_;
        if (base.world && base.world!=world_) throw std::logic_error("Replication stream belongs to another world");
        if (!streams_.contains(p.target_)) streams_.insert(p.target_);
        p.revision_=revision_;
        p.next_.generation=base.generation;
        p.next_.world=world_;
        p.next_.revision=revision_;
        p.next_.through=published_last_;
        if (!full && base.revision==revision_) return p;
        packet message;
        message.full=full;
        message.world_id=world_;
        message.base_revision=full ? 0 : base.revision;
        message.revision=revision_;
        message.correction_revision=correction_;
        message.restored_tick=tick_;
        p.correction_=correction_>base.revision;
        for (const auto& [key,v] : observed_) {
            auto prev=base.values.find(key);
            const bool known=prev!=base.values.end();
            if (v->removed && (full || (!known && key<=base.through))) continue;
            if (!v->removed) p.next_.values.emplace(key,v);
            if (!full && known && prev->second==v) continue;
            record r{key,v->type,v->removed,{}};
            for (const auto& [name,value] : v->values) {
                if (!full && known) {
                    const auto& fields=prev->second->values;
                    auto old=fields.find(name);
                    if (old!=fields.end() && (old->second==value || old->second->bytes==value->bytes)) continue;
                }
                r.values.emplace(name,value->bytes);
            }
            if (full || r.removed || !r.values.empty()) message.records.push_back(std::move(r));
        }
        if (full || !message.records.empty() || (base.revision && base.revision!=revision_) || p.correction_)
            p.bytes_=jai::to_binary_string(e,message);
        return p;
    }
public:
    prepared prepare_delta(engine& e) { return prepare(e,default_stream_,false); }
    prepared prepare_full(engine& e) { return prepare(e,default_stream_,true); }
    prepared prepare_delta(engine& e,stream& s) { return prepare(e,s,false); }
    prepared prepare_full(engine& e,stream& s) { return prepare(e,s,true); }

    // A slow recipient still needs a final state even after the others have committed its destruction.
    void collect_destroyed() {
        ++publication_id_;
        auto floor=revision_;
        for (const auto& weak : streams_) {
            if (auto s=weak.lock()) floor=std::min(floor,s->revision);
        }
        std::erase_if(items_,[&](const auto& pair){
            if (!std::visit([](const auto& p){return p->destroyed();},pair.second)) return false;
            auto seen=observed_.find(pair.first);
            if (!streams_.empty() && (seen==observed_.end() || !seen->second->removed || seen->second->revision>floor)) return false;
            observed_.erase(pair.first);
            return true;
        });
    }

    apply_result apply(engine& e,const std::string& bytes) {
        auto message=jai::from_binary_string<packet>(e,bytes);
        if (message.version!=protocol_version || !message.world_id || !message.revision ||
            message.base_revision>=message.revision || message.correction_revision>message.revision ||
            (message.full && message.base_revision)) throw std::runtime_error("Replication version mismatch");
        if (world_ && message.world_id!=world_) return apply_result::wrong_world;
        if (message.revision<=revision_) return apply_result::stale;
        if (!message.full && message.base_revision!=revision_) return apply_result::gap;
        if (applying_) throw std::logic_error("Recursive replication apply");
        applying_=true;
        struct reset { bool& flag; ~reset(){ flag=false; } } guard{applying_};
        check_layouts(e);
        std::vector<std::unique_ptr<detail::staged_field>> writes;
        struct event { item value; bool created, removed; };
        std::map<object_id,event> events;
        for (auto& r : message.records) {
            if (r.id<=0 || events.contains(r.id)) throw std::runtime_error("Invalid replica id");
            const auto it=items_.find(r.id);
            bool created=it==items_.end();
            auto value=created ? make(e,r) : it->second;
            std::visit([&]<class T>(const handle<T>& p) {
                if (r.type!=type_name<T>(e)) throw std::runtime_error("Replica type changed");
                const auto& fields=layout_for<T>(e).fields;
                for (auto& [name,data] : r.values) {
                    auto found=fields.find(name);
                    if (found==fields.end()) throw std::runtime_error("Unknown replicated field '"+r.type+"."+name+"'");
                    const auto& b=found->second;
                    writes.push_back(b.route->stage(e,b.resolve(*p->self(),name),data));
                }
                if ((created || message.full) && fields.size()!=r.values.size()) throw std::runtime_error("Incomplete replica: "+r.type);
            },value);
            events.emplace(r.id,event{value,created,r.removed});
        }
        if (message.full) for (auto& [id,v] : items_) events.try_emplace(id,event{v,false,true});
        std::map<object_id,item> additions;
        for (auto& [id,ev] : events) if (ev.created && !ev.removed) additions.emplace(id,ev.value);
        std::map<object_id,detail::image_ptr> captured, mirrored;
        std::size_t attempted=0;
        try {
            // Count the setter before calling it: a throwing setter can already have written.
            while (attempted<writes.size()) writes[attempted++]->apply();
            for (auto& [id,ev] : events) {
                if (ev.removed) continue;
                auto it=observed_.find(id);
                const detail::image_ptr prior=it==observed_.end() ? nullptr : it->second;
                auto next=std::visit([&](const auto& h){return capture(e,h,prior,message.revision);},ev.value);
                captured.emplace(id,next);
                mirrored.emplace(id,std::move(next));
            }
        } catch (...) {
            auto failure=std::current_exception();
            bool restored=true;
            while (attempted) {
                try { writes[--attempted]->undo(); }
                catch (...) { restored=false; }
            }
            if (!restored) std::throw_with_nested(std::runtime_error("Replication setter refused restoration"));
            std::rethrow_exception(failure);
        }
        auto& mirror=*default_stream_.state_;
        items_.merge(additions);
        for (auto& [id,ev] : events) {
            last_=std::max(last_,id);
            observed_.erase(id);
            mirror.values.erase(id);
            if (ev.removed) {
                std::visit([](const auto& p){p->destroy();},ev.value);
                items_.erase(id);
            }
        }
        observed_.merge(captured);
        mirror.values.merge(mirrored);
        mirror.world=world_=message.world_id;
        mirror.revision=revision_=message.revision;
        mirror.through=last_;
        ++mirror.generation;
        ++publication_id_;
        correction_=message.correction_revision;
        tick_=message.restored_tick;
        std::exception_ptr first;
        for (auto& op : writes) {
            try { op->notify(); }
            catch (...) { if (!first) first=std::current_exception(); }
        }
        for (auto& [id,ev] : events) {
            std::visit([&](const auto& p){dispatch(p,ev.created,ev.removed,first);},ev.value);
        }
        if (first) std::rethrow_exception(first);
        return apply_result::applied;
    }
};
}
