#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/core/registrar.hpp>
#include <jaiscript/properties/macros.hpp>
#include <jaiscript/replication/pool.hpp>
#include <jaiscript/core/static_binder_impl.hpp>

namespace replication_cases {
    struct unit { virtual ~unit()=default; int hp=0; };
    struct boss : unit { int bonus=1; };
    struct fragile {
        int a=0, b=0;
        mutable int reads=0;
        int read() const { ++reads; return b; }
        void write(int n) {
            b=n;
            if (n==13) throw std::runtime_error("setter rejected 13");
        }
    };
    struct native {
        int hp = 0;
        int score = 0;
        int local = 0;
        int read() const { return score; }
        void write(int n) { score=n; }
    };
    struct fixed { int hp = 0; };
    struct external { int hp = 0; };
    template<class T> struct box { T value{}; };
    struct owned : jai::property_owner<owned> {
        JAI_NAMED_PROPERTY((int, jai::replicated), "slot", buildingSlot, 0);
        JAI_PROPERTY((int, jai::observable | jai::replicated), hp, 0);
        JAI_PROPERTY((std::vector<int>, jai::replicated), items);
        JAI_PROPERTY((int), local, 0);
    };
}

JAI_STATIC_BINDER(replication_cases::fixed,"Fixed",.property("hp",&replication_cases::fixed::hp,jai::replicated));
JAI_TEMPLATE_BINDER_NAMED(ReplicationBox,replication_cases::box,"ReplicationBox",
    .property("value",&replication_cases::box<T>::value,jai::replicated));
static jai::registrar<replication_cases::external,void> test_replication_registrar("ExternalReplica",[](auto& b) {
    b.property("hp",&replication_cases::external::hp,jai::replicated);
});

namespace jai::foundry::tests {
class replication_tests : public suite {
public:
    replication_tests() : suite("Replication") {}
    void forge_tests() override {
        using namespace replication_cases;
        test("reject_dynamic_subclass", [this] {
            replication::pool<unit> p;
            std::shared_ptr<unit> base=std::make_shared<boss>();
            check_throws([&]{p.spawn(base);});
            check_eq(replication::object_id{1},p.spawn(std::make_shared<unit>())->id());
        });
        test("setter_failure_is_retryable", [this] {
            auto e=make_engine();
            dynamic_binder<fragile>(*e,"Fragile")
                .property("a",&fragile::a,jai::replicated)
                .property("b",&fragile::read,&fragile::write,jai::replicated).build();
            replication::pool<fragile> src,dst;
            int spawns=0, updates=0;
            dst.on_spawn<fragile>([&](auto){++spawns;});
            dst.on_update<fragile>([&](auto){++updates;});
            auto a=src.spawn(std::make_shared<fragile>());
            auto start=src.prepare_full(*e);
            dst.apply(*e,start.bytes());
            start.commit();
            auto old=dst.revision();
            auto peer=dst.find<fragile>(a->id())->self();
            auto b=src.spawn(std::make_shared<fragile>());
            a->self()->a=8;
            a->self()->b=13;
            auto bad=src.prepare_delta(*e);
            check_throws([&]{dst.apply(*e,bad.bytes());});
            check_eq(0,peer->a);
            check_eq(0,peer->b);
            check_eq(old,dst.revision());
            check_true(!dst.find<fragile>(b->id()));
            a->self()->b=9;
            dst.apply(*e,src.prepare_delta(*e).bytes());
            check_eq(2,spawns);
            check_eq(1,updates);
            check_eq(9,peer->b);
        });
        test("throwing_destroy_still_finishes_packet", [this] {
            auto e=make_engine();
            replication::pool<owned> src,dst;
            auto a=src.spawn(std::make_shared<owned>());
            auto b=src.spawn(std::make_shared<owned>());
            auto initial=src.prepare_full(*e);
            dst.apply(*e,initial.bytes());
            initial.commit();
            int calls=0;
            dst.on_destroy<owned>([&](auto p) {
                ++calls;
                if (p->id()==a->id()) throw std::runtime_error("first");
                throw std::runtime_error("second");
            });
            a->destroy(); b->destroy();
            auto packet=src.prepare_delta(*e);
            std::string error;
            try {dst.apply(*e,packet.bytes());} catch(const std::exception& ex) {error=ex.what();}
            check_eq(std::string("first"),error);
            check_eq(2,calls);
            check_true(!dst.find<owned>(a->id()) && !dst.find<owned>(b->id()));
            check_true(dst.apply(*e,packet.bytes())==replication::apply_result::stale);
        });
        test("unknown_field_names_type_and_key", [this] {
            auto e=make_engine();
            replication::pool<owned> src,dst;
            src.spawn(std::make_shared<owned>());
            auto msg=from_binary_string<replication::packet>(*e,src.prepare_full(*e).bytes());
            auto& r=msg.records.front();
            r.values["missing_slot"]=r.values.at("hp");
            r.values.erase("hp");
            std::string error;
            try {dst.apply(*e,to_binary_string(*e,msg));} catch(const std::exception& ex) {error=ex.what();}
            check_true(error.find("missing_slot")!=std::string::npos && error.find(r.type)!=std::string::npos,error);
        });
        test("one_publication_for_all_streams", [this]() {
            auto e=make_engine();
            dynamic_binder<fragile>(*e,"Fragile")
                .property("b",&fragile::read,&fragile::write,jai::replicated).build();
            replication::pool<fragile,owned> src,dst;
            replication::stream one,two;
            auto p=src.spawn(std::make_shared<fragile>());
            auto n=src.spawn(std::make_shared<owned>());
            n->self()->buildingSlot=12;
            auto frame=src.publish(*e);
            auto first=frame.prepare_full(one);
            p->self()->b=7;
            src.mark_correction(85);
            auto second=frame.prepare_full(two);
            check_eq(first.bytes(),second.bytes());
            check_eq(1,p->self()->reads);
            auto msg=from_binary_string<replication::packet>(*e,first.bytes());
            check_true(msg.records.back().values.contains("slot"));
            dst.apply(*e,second.bytes());
            check_eq(12,dst.find<owned>(n->id())->self()->buildingSlot.get());
            first.commit(); second.commit();
            auto next=src.publish(*e);
            check_true(next.prepare_delta(one).correction());
            check_true(!next.prepare_delta(one).empty());
            check_true(!next.prepare_delta(two).empty());
            check_eq(2,p->self()->reads);
            check_throws([&]{(void)frame.prepare_delta(one);});
        });
        test("a_throwing_spawn_does_not_skip_destroy_or_other_spawns", [this] {
            auto e=make_engine();
            replication::pool<owned> src,dst;
            auto a=src.spawn(std::make_shared<owned>());
            auto b=src.spawn(std::make_shared<owned>());
            a->destroy();
            std::vector<int> calls;
            dst.on_spawn<owned>([&](auto p){
                calls.push_back(static_cast<int>(p->id()));
                if (p->id()==a->id()) throw std::runtime_error("spawn");
            });
            dst.on_destroy<owned>([&](auto){calls.push_back(-1);});
            auto packet=src.prepare_delta(*e);
            check_throws([&]{dst.apply(*e,packet.bytes());});
            check_true((calls==std::vector<int>{1,-1,2}));
            check_true(!dst.find<owned>(a->id()) && dst.find<owned>(b->id()));
            check_true(dst.apply(*e,packet.bytes())==replication::apply_result::stale);
        });
        test("late_join_and_replay", [this]() {
            auto e=make_engine();
            replication::pool<owned> server(42), a, b;
            replication::stream one,two;
            auto p=server.spawn(std::make_shared<owned>());
            auto& health=p->self()->hp.get();
            auto& items=p->self()->items.get();
            health=100;
            auto start=server.prepare_full(*e,one);
            a.apply(*e,start.bytes());
            start.commit();
            const auto unchanged=server.field_revision(p->id(),"items");
            health=80;
            auto join=server.prepare_full(*e,two);
            b.apply(*e,join.bytes());
            join.commit();
            check_eq(unchanged,server.field_revision(p->id(),"items"));
            check_true(server.field_revision(p->id(),"hp")>unchanged);
            auto older=server.prepare_delta(*e,one);
            check_true(b.apply(*e,older.bytes())==replication::apply_result::stale);
            older.commit();
            health=50;
            items.push_back(7);
            auto later=server.prepare_delta(*e,one);
            check_true(a.apply(*e,later.bytes())==replication::apply_result::gap);
            check_eq(100,a.find<owned>(p->id())->self()->hp.get());
            a.apply(*e,older.bytes());
            a.apply(*e,later.bytes());
            later.commit();
            auto to_b=server.prepare_delta(*e,two);
            b.apply(*e,to_b.bytes());
            to_b.commit();
            check_eq(7,b.find<owned>(p->id())->self()->items.get().front());
            auto old_revision=server.revision();
            health=100;
            items.clear();
            server.mark_correction(12);
            auto correction=server.prepare_delta(*e,two);
            check_true(server.revision()>old_revision);
            check_true(correction.correction());
            b.apply(*e,correction.bytes());
            correction.commit();
            check_eq(100,b.find<owned>(p->id())->self()->hp.get());
            check_true(b.apply(*e,join.bytes())==replication::apply_result::stale);
            check_true(server.prepare_delta(*e,two).empty());
            check_true(b.prepare_delta(*e).empty());
            check_eq(std::uint64_t{12},b.restored_tick());
            check_eq(server.revision(),b.correction_revision());
            p->destroy();
            auto remove=server.prepare_delta(*e,two);
            b.apply(*e,remove.bytes());
            remove.commit();
            server.collect_destroyed();
            check_true(server.find<owned>(p->id())!=nullptr);
            auto slow=server.prepare_delta(*e,one);
            check_true(a.apply(*e,slow.bytes())==replication::apply_result::applied);
            slow.commit();
            server.collect_destroyed();
            check_true(!server.find<owned>(p->id()) && !a.find<owned>(p->id()));
            replication::pool<owned> other(43);
            check_true(b.apply(*e,other.prepare_full(*e).bytes())==replication::apply_result::wrong_world);
        });
        test("external_registration_and_stream_isolation", [this]() {
            auto e=make_engine();
            bind_registrar(e,only<external>());
            using boxed=replication_cases::box<int>;
            e->bind_static_type<boxed>();
            replication::pool<external,boxed> src,dst;
            auto value=src.spawn(std::make_shared<external>());
            auto other=src.spawn(std::make_shared<boxed>());
            other->self()->value=7;
            auto full=src.prepare_full(*e);
            dst.apply(*e,full.bytes());
            full.commit();
            check_eq(7,dst.find<boxed>(other->id())->self()->value);
            value->self()->hp=12;
            replication::stream late;
            auto first=src.prepare_full(*e,late);
            first.commit();
            check_true(src.prepare_delta(*e,late).empty());
            auto pending=src.prepare_delta(*e);
            auto decoded=from_binary_string<replication::packet>(*e,pending.bytes());
            check_eq(size_t(1),decoded.records.size());
            check_eq(size_t(1),decoded.records.front().values.size());
            check_true(decoded.records.front().values.contains("hp"));
            dst.apply(*e,pending.bytes());
            pending.commit();
            check_eq(12,dst.find<external>(value->id())->self()->hp);
            value->self()->hp=10;
            value->self()->hp=12;
            check_true(src.prepare_delta(*e).empty());
        });
        test("external_fields", [this]() {
            auto e=make_engine();
            dynamic_binder<native>(*e,"Native")
                .property("hp",&native::hp,jai::replicated)
                .property("score",&native::read,&native::write,jai::replicated)
                .property("local",&native::local).build();
            jai_static_type<fixed>::bind_to(*e);
            replication::pool<native,fixed> src,dst;
            auto n=src.spawn(std::make_shared<native>());
            auto f=src.spawn(std::make_shared<fixed>());
            e->add_global("actor",n->self());
            e->execute("actor.hp=7; actor.score=3; actor.local=99;");
            f->self()->hp=8;
            auto packet=src.prepare_full(*e);
            dst.apply(*e,packet.bytes());
            packet.commit();
            auto peer=dst.find<native>(n->id())->self();
            check_eq(7,peer->hp);
            check_eq(3,peer->score);
            check_eq(0,peer->local);
            check_eq(8,dst.find<fixed>(f->id())->self()->hp);
            check_true(src.prepare_delta(*e).empty());
            n->self()->score=6;
            auto pending=src.prepare_delta(*e);
            check_eq(pending.bytes(),src.prepare_delta(*e).bytes());
            dst.apply(*e,pending.bytes());
            pending.commit();
            check_eq(6,peer->score);
            check_true(src.prepare_delta(*e).empty());
        });
        test("delivery_and_lifecycle", [this]() {
            auto e=make_engine();
            jai_static_type<fixed>::bind_to(*e);
            replication::pool<fixed> src,dst;
            std::vector<int> events;
            dst.on_spawn<fixed>([&](auto p){events.push_back(p->self()->hp);});
            dst.on_update<fixed>([&](auto p){events.push_back(p->self()->hp+100);});
            dst.on_destroy<fixed>([&](auto p){events.push_back(-p->self()->hp);});
            auto x=src.spawn(std::make_shared<fixed>());
            auto y=src.spawn(std::make_shared<fixed>());
            x->self()->hp=1;
            y->self()->hp=2;
            y->destroy();
            auto first=src.prepare_delta(*e);
            auto duplicate=src.prepare_delta(*e);
            check_eq(first.bytes(),duplicate.bytes());
            x->self()->hp=5;
            dst.apply(*e,first.bytes());
            first.commit();
            check_throws([&]{duplicate.commit();});
            src.collect_destroyed();
            auto identity=dst.find<fixed>(x->id());
            check_true(identity && identity->self()->hp==1);
            check_true(!dst.find<fixed>(y->id()));
            auto changed=src.prepare_delta(*e);
            dst.apply(*e,changed.bytes());
            changed.commit();
            check_true(dst.find<fixed>(x->id())==identity);
            x->destroy();
            auto empty_world=src.prepare_full(*e);
            dst.apply(*e,empty_world.bytes());
            check_true(!dst.find<fixed>(x->id()));
            check_true((events==std::vector<int>{1,2,-2,105,-5}));
        });
        test("owner_changes", [this]() {
            auto e=make_engine();
            replication::pool<owned> src,dst;
            auto actor=src.spawn(std::make_shared<owned>());
            auto full=src.prepare_full(*e);
            dst.apply(*e,full.bytes());
            full.commit();
            auto peer=dst.find<owned>(actor->id())->self();
            int called=0;
            auto receiver=peer->hp.on_change.connect([&](const int&,const int&) { called=peer->items.get().at(0); });
            actor->self()->items.get().push_back(42);
            actor->self()->hp=3;
            actor->self()->local=25;
            const auto saved=to_binary(*e,*actor->self());
            check_true(!saved.empty());
            auto delta=src.prepare_delta(*e);
            dst.apply(*e,delta.bytes());
            delta.commit();
            check_eq(0,peer->local.get());
            check_eq(42,called);
            actor->destroy();
            auto bye=src.prepare_delta(*e);
            dst.apply(*e,bye.bytes());
            bye.commit();
            src.collect_destroyed();
            check_true(!dst.find<owned>(actor->id()));
        });
    }
};
}
FOUNDRY_REGISTER(jai::foundry::tests::replication_tests)
