#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <windows.h>
#include "DWriteTextSystem.h"
#include "CharacterVitalsComponent.h"
#include "Gameplay/Inventory/InventorySystem.h"

// Панель запоминает адрес и ID выбранной вещи. Перед переносом сверяем их:
// после смены страницы или удаления предмета нельзя переместить его соседа.
class InventoryHud
{
    using Loc = InventorySystem::Location;
    using Kind = Loc::Kind;
    using Slot = EquipmentSlot;
    using Color = D2D1::ColorF;
    struct Rect { float x, y, w, h; };
    struct SlotInfo { Slot slot; const wchar_t* name; };
    inline static constexpr SlotInfo Clothes[] = {
        {Slot::Head,L"Голова"}, {Slot::Face,L"Лицо"},
        {Slot::Eyes,L"Очки"}, {Slot::Ears,L"Гарнитура"},
        {Slot::Torso,L"Футболка"}, {Slot::Outerwear,L"Куртка"},
        {Slot::Armor,L"Бронежилет"}, {Slot::Rig,L"Разгрузка"},
        {Slot::Hands,L"Перчатки"}, {Slot::Belt,L"Пояс"},
        {Slot::Legs,L"Брюки"}, {Slot::Feet,L"Обувь"},
        {Slot::Backpack,L"Рюкзак"}
    };
    inline static constexpr SlotInfo Weapons[] = {
        {Slot::PrimaryWeapon,L"Основное оружие"}, {Slot::SecondaryWeapon,L"Дополнительное"},
        {Slot::Holster,L"Кобура"}
    };
    static constexpr float Width = 1240, Height = 766;
    static constexpr std::size_t PageSize = 20;
    static constexpr Rect CloseButton{1134,18,78,34}, Back{1128,472,39,34}, Next{1173,472,39,34};
    static constexpr Rect Hand{438,528,364,91}, Take{28,538,366,42};
    static constexpr Rect Unlink{28,587,178,38}, Drop{214,587,180,38};
    static Rect Cloth(std::size_t i)
    {
        return {846.f+float(i%5)*74,105.f+float(i/5)*65,70,61};
    }
    static Rect Tile(std::size_t i)
    {
        return {846.f+float(i%5)*74,510.f+float(i/5)*57,70,54};
    }
    static constexpr Rect NearBack{310,67,39,34}, NearNext{355,67,39,34};
    std::size_t nearPage=0;
    static Rect NearbyTile(std::size_t i) { return {28,105.f+float(i)*56,366,53}; }
    static Rect Rack(std::size_t i) { return {846,303.f+float(i)*55,366,52}; }
    static Rect Key(std::size_t i) { return {483.f+float(i)*93,660,88,78}; }
    static float Scale(float w,float h)
    {
        return (std::max)(.01f,(std::min)({(w-20)/Width,(h-20)/Height,1.6f}));
    }

    struct Page
    {
        const InventoryContainer* bag = nullptr;
        std::size_t start = 0, count = 0;
    };
    Page Current(const InventoryComponent& inv, const ContainerRegistry& storage) const
    {
        Page result;
        for (auto id : inv.containerIDs)
        {
            const auto* bag = storage.Get(id);
            if (!bag || bag->cells.empty()) continue;
            const auto size = (bag->cells.size()+PageSize-1)/PageSize;
            if (page >= result.count && page < result.count + size)
            {
                result.bag = bag;
                result.start = (page-result.count)*PageSize;
            }
            result.count += size;
        }
        return result;
    }

    float mx = -1, my = -1, pressX = 0, pressY = 0;
    bool lastLeft = true, lastRight = true, dragging = false;
    std::array<bool,3> lastKey{};
    std::size_t page = 0;
    Loc selected{}, pressed{};
    InventoryCell expected{};
    Entity pendingDrop = INVALID_ENTITY;
    const wchar_t* message = nullptr;
    bool error = false;

    bool Hover(Rect r) const { return mx >= r.x && mx < r.x+r.w && my >= r.y && my < r.y+r.h; }
    Loc Hit(const Page& view) const
    {
        if (Hover(Hand)) return Loc::Held();
        for (std::size_t i=0; i<std::size(Clothes); ++i)
            if (Hover(Cloth(i))) return Loc::Worn(Clothes[i].slot);
        for (std::size_t i=0; i<std::size(Weapons); ++i)
            if (Hover(Rack(i))) return Loc::Worn(Weapons[i].slot);
        if (view.bag)
            for (std::size_t i=0; i<PageSize && view.start+i<view.bag->cells.size(); ++i)
                if (Hover(Tile(i))) return Loc::Cargo({view.bag->id,view.start+i});
        return {};
    }
    void Reset()
    {
        selected = pressed = {};
        expected = {};
        pendingDrop = INVALID_ENTITY;
        dragging = error = false;
        message = nullptr;
    }

public:
    bool open = false;
    struct Nearby { Entity entity; InventoryCell cell; float distance; };
    std::vector<Nearby> nearby;
    struct Action { bool refresh = false; Entity drop = INVALID_ENTITY; Entity pickup = INVALID_ENTITY; bool dropHeld = false; };

    void WorldResult(bool pickup,bool success)
    {
        error=!success;
        message=pickup ? (success?L"Предмет подобран":L"Проверь руки и место в инвентаре")
                       : (success?L"Предмет на земле":L"Не удалось бросить предмет");
    }

    void Show(const InventoryComponent&, const ContainerRegistry&)
    {
        Reset();
        open = true;
        lastLeft = lastRight = true;
        lastKey.fill(true);
        page = nearPage = 0;
    }

    Action Update(ECSRegistry& registry, Entity owner, HWND window, float w, float h,
        bool left, bool right, std::array<bool,3> keys, bool enabled)
    {
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) { open = false; return {}; }
        const auto& storage = registry.Context<ContainerRegistry>();
        auto view = Current(*inv,storage);
        if (!view.bag) { page = 0; view = Current(*inv,storage); }
        const float scale = Scale(w,h);
        POINT point{};
        RECT rect{};
        const bool focused = GetForegroundWindow()==window && GetCursorPos(&point) &&
            ScreenToClient(window,&point) && GetClientRect(window,&rect) && rect.right && rect.bottom;
        mx = focused ? (point.x*w/rect.right-w/2)/scale+Width/2 : -1;
        my = focused ? (point.y*h/rect.bottom-h/2)/scale+Height/2 : -1;
        const bool click = left && !lastLeft, up = !left && lastLeft, cancel = right && !lastRight;
        lastLeft = left;
        lastRight = right;
        auto key = inv->InvalidSlot;
        for (std::size_t i=0; i<keys.size(); ++i)
            if ((keys[i] && !lastKey[i]) || (click && Hover(Key(i)))) key = i;
        lastKey = keys;
        if (click && focused && Hover(CloseButton)) { open = false; return {}; }
        if (!focused || !enabled || cancel) { Reset(); return {}; }

        auto read = [&](Loc loc) -> InventoryCell
        {
            const auto* cell = InventorySystem::ResolveLocation(registry,owner,loc);
            return cell ? *cell : InventoryCell{};
        };
        if (selected.kind != Kind::None && read(selected) != expected) { Reset(); return {}; }
        auto finish = [&](InventoryOperation op) -> Action
        {
            pressed = {};
            dragging = false;
            if (op) { Reset(); return {true}; }
            error = true;
            switch (op.status)
            {
            case InventoryStatus::InventoryFull: message = L"Нет свободных ячеек"; break;
            case InventoryStatus::HandsBusy: message = L"Сначала освободите руки"; break;
            case InventoryStatus::EmptySlot: message = L"Слот пуст"; break;
            case InventoryStatus::ItemNotStored: message = L"Предмет больше недоступен"; break;
            default: message = L"Несовместимые слоты"; break;
            }
            return {};
        };
        auto transfer = [&](Loc from,Loc to)
        {
            return finish(InventorySystem::Transfer(registry,owner,from,to));
        };
        const auto nearPages=(nearby.size()+4)/5;
        if (nearPage>=nearPages) nearPage=0;
        if (click && nearPages>1 && (Hover(NearBack)||Hover(NearNext))){
            nearPage=(nearPage+(Hover(NearBack)?nearPages-1:1))%nearPages;
            return {};
        }
        if (click)
            for (std::size_t i=0;i+nearPage*5<nearby.size() && i<5;++i)
                if (Hover(NearbyTile(i))) {
                    Reset();
                    return {false,INVALID_ENTITY,nearby[i+nearPage*5].entity};
                }
        const auto at = Hit(view);
        const auto held = read(Loc::Held());
        const auto focus = expected.IsEmpty() ? held : expected;
        if (click || inv->IsValidSlot(key))
        {
            message = nullptr;
            error = false;
            if (!click || !Hover(Drop)) pendingDrop = INVALID_ENTITY;
        }
        if (inv->IsValidSlot(key))
        {
            if (!expected.IsEmpty())
            {
                const auto op = InventorySystem::BindTarget(registry,owner,key,expected);
                if (!op) return finish(op);
                Reset();
                message = L"Быстрая клавиша назначена";
                return {true};
            }
            if (inv->shortcuts[key].IsEmpty()) { message = L"Сначала выберите предмет"; return {}; }
            return finish(InventorySystem::SelectSlot(registry,owner,key));
        }
        if (click && (Hover(Back) || Hover(Next)) && view.count)
        {
            page = (page+(Hover(Back) ? view.count-1 : 1))%view.count;
            return {};
        }
        if (click && Hover(Drop) && focus.Item()!=INVALID_ITEM_ID && focus==held)
        {
            Reset();
            return {false,INVALID_ENTITY,INVALID_ENTITY,true};
        }
        if (click && Hover(Drop) && focus.Weapon()!=INVALID_ENTITY)
        {
            if (pendingDrop != focus.Weapon()) { pendingDrop = focus.Weapon(); return {}; }
            Reset();
            return {false,focus.Weapon()};
        }
        if (click && Hover(Unlink))
        {
            const auto bound = inv->ShortcutFor(focus);
            if (inv->IsValidSlot(bound)) return finish(InventorySystem::BindShortcut(registry,owner,bound,{}));
            return {};
        }
        if (click && Hover(Take) && !focus.IsEmpty())
        {
            if (selected.kind != Kind::None && selected.kind != Kind::Held)
                return transfer(selected,Loc::Held());
            return finish(InventorySystem::StowHands(registry,owner));
        }

        // При переносе через зажатую ЛКМ меняем данные только в момент отпускания.
        if (click && at.kind != Kind::None)
        {
            if (selected.kind != Kind::None)
            {
                if (at == selected) { Reset(); return {}; }
                return transfer(selected,at);
            }
            const auto target = read(at);
            if (target.IsEmpty())
            {
                if (!held.IsEmpty() && at.kind != Kind::Held) return transfer(Loc::Held(),at);
                return {};
            }
            selected = pressed = at;
            expected = target;
            pressX = mx;
            pressY = my;
        }
        if (pressed.kind != Kind::None && (left || up) &&
            (std::abs(mx-pressX)>5 || std::abs(my-pressY)>5)) dragging = true;
        if (up && pressed.kind != Kind::None)
        {
            const auto start = pressed;
            pressed = {};
            if (dragging)
            {
                dragging = false;
                for (std::size_t i=0; i<inv->SlotCount; ++i)
                    if (Hover(Key(i))) return finish(InventorySystem::BindTarget(registry,owner,i,expected));
                if (at.kind != Kind::None && at != start) return transfer(start,at);
                Reset();
            }
        }
        return {};
    }
public:
    // Контуры в сетке 32×32. Одна геометрия для пустых слотов и миниатюр вещей.
    static void Icon(DWriteTextSystem& text, Slot slot, float x, float y, float k, Color color)
    {
        auto path = [&](std::initializer_list<int> data)
        {
            auto it = data.begin();
            float a = x + *it++ * k, b = y + *it++ * k;
            while (it != data.end())
            {
                const float c = x + *it++ * k, d = y + *it++ * k;
                text.DrawStroke(a,b,c,d,1.65f*k,color);
                a=c; b=d;
            }
        };
        switch (slot)
        {
        case Slot::Head:
            path({2,20,4,12,10,6,20,6,26,10,29,18,16,19,14,25,8,25,7,21,2,20});
            path({5,16,13,16,16,19}); path({20,6,20,12,26,12}); break;
        case Slot::Face:
            path({8,27,6,14,8,7,13,4,19,4,24,7,26,14,24,27,16,30,8,27});
            path({9,12,23,12,22,17,17,16,10,17,9,12}); path({13,23,19,23}); break;
        case Slot::Eyes:
            path({2,11,10,9,22,9,30,11,28,21,21,22,16,17,11,22,4,21,2,11});
            path({7,17,11,13}); path({21,17,25,13}); break;
        case Slot::Ears:
            path({4,19,4,12,8,6,16,4,24,6,28,12,28,19});
            path({3,16,9,16,9,25,4,25,3,16}); path({29,16,23,16,23,25,28,25,29,16});
            path({24,25,20,29,14,29}); break;
        case Slot::Torso: case Slot::Outerwear:
            path({3,12,10,6,13,6,16,9,19,6,22,6,29,12,26,18,23,16,23,28,9,28,9,16,6,18,3,12});
            if (slot==Slot::Outerwear) { path({16,9,16,28}); path({10,22,13,22}); path({19,22,22,22}); } break;
        case Slot::Armor: case Slot::Rig:
            path({5,26,5,16,8,11,8,4,12,4,13,8,19,8,20,4,24,4,24,11,27,16,27,26,22,29,10,29,5,26});
            if (slot==Slot::Armor) path({10,14,13,12,19,12,22,14,22,23,10,23,10,14});
            else { path({5,17,27,17}); path({12,17,12,26}); path({20,17,20,26}); } break;
        case Slot::Hands:
            path({10,29,8,24,2,16,4,14,10,18,8,7,11,6,13,15,13,3,16,3,17,14,19,4,22,5,21,15,25,8,28,9,25,22,22,29,10,29});
            path({10,24,24,24}); break;
        case Slot::Belt:
            path({2,12,30,12,30,21,2,21,2,12}); path({11,10,21,10,21,23,11,23,11,10});
            path({16,16,21,16}); path({6,16,8,16}); break;
        case Slot::Legs:
            path({8,4,24,4,26,29,19,29,16,14,13,29,6,29,8,4});
            path({8,8,24,8}); path({7,15,12,15}); path({20,15,25,15}); break;
        case Slot::Feet:
            path({6,5,19,5,18,15,23,20,29,22,30,27,4,27,4,21,6,15,6,5});
            path({4,23,18,23,21,25}); path({13,10,18,10}); path({13,14,18,14}); break;
        case Slot::Backpack:
            path({5,26,5,11,9,6,23,6,27,11,27,26,24,29,8,29,5,26});
            path({12,6,12,3,20,3,20,6}); path({9,25,9,16,23,16,23,25,9,25}); path({11,11,21,11}); break;
        default:
            path({4,11,16,5,28,11,28,23,16,29,4,23,4,11,16,17,28,11});
            path({16,17,16,29}); path({10,8,22,14}); break;
        }
    }

    static void Gun(DWriteTextSystem& text,float x,float y,float k,bool pistol, Color color)
    {
        auto box = [&](float a,float b,float w,float h)
            { text.DrawFilledRect(x+a*k,y+b*k,w*k,h*k,color); };
        auto bar = [&](float a,float b,float c,float d,float width)
            { text.DrawStroke(x+a*k,y+b*k,x+c*k,y+d*k,width*k,color); };
        if (pistol)
        {
            box(23,7,51,9); box(26,5,4,2); box(68,4,3,3); box(26,16,36,4);
            bar(35,18,29,37,11); box(22,35,14,3); bar(37,27,49,27,2);
            bar(49,27,52,19,2); bar(43,19,44,23,2);
            return;
        }
        box(2,14,5,15); box(5,14,19,6); bar(6,27,22,18,4);
        box(21,15,12,4); box(30,11,30,12); box(60,12,21,8);
        box(81,14,14,3); box(94,13,5,5); box(77,8,2,6);
        box(37,6,13,5); box(34,3,19,5); box(51,2,3,7);
        bar(39,22,34,35,7); bar(52,22,56,35,9); bar(55,34,60,37,8);
        bar(40,28,47,28,2); bar(47,28,48,22,2);
    }

public:
    static void DrawCondition(DWriteTextSystem& text,const CharacterVitalsComponent* vitals)
    {
        using Part=CharacterBodyPart;
        const Color white(0xe4e7de), gold(0xe9c887), red(0xf17c64);
        text.DrawFilledRect(438,67,364,412,Color(0x101411,.49f));
        text.DrawSmallTextLineColor(L"СОСТОЯНИЕ",451,74,160,white);
        if (!vitals) return;
        const auto severity=[&](Part p){return vitals->body.Severity(p,vitals->maxHealth);};
        auto color=[&](Part p){float s=severity(p);return s>.5f?red:s>.001f?gold:Color(0xb7c5b7);};
        // Horizontal sections of a front view. Player's right appears on the left.
        auto section=[&](Part p,int side,std::initializer_list<std::array<float,3>> bands)
        {
            auto a=*bands.begin();
            for(auto b:bands){
                for(float y=a[0];y<b[0];y+=2){
                    float t=(y-a[0])/(b[0]-a[0]);
                    float lo=a[1]+(b[1]-a[1])*t,hi=a[2]+(b[2]-a[2])*t;
                    float x=620+(side<0?-hi:lo);
                    text.DrawFilledRect(x,y,hi-lo,2,color(p));
                    text.DrawFilledRect(x,y,(hi-lo)*.31f,2,Color(0x1b241e,.23f));
                }
                a=b;
            }
        };
        section(Part::Head,1,{{104,-6,6},{110,-17,17},{124,-20,20},{144,-16,16},{156,-7,7}});
        section(Part::Torso,1,{{158,-13,13},{170,-43,43},{200,-44,44},{240,-32,32},{264,-37,37},{284,-34,34}});
        for(int side:{-1,1}){
            section(side<0?Part::RightArm:Part::LeftArm,side,{{172,46,54},{184,47,63},{220,51,70},{236,57,74},{246,58,79},{286,75,87},{302,73,93},{316,79,91}});
            section(side<0?Part::RightLeg:Part::LeftLeg,side,{{286,2,36},{306,3,39},{358,11,35},{370,13,35},{386,12,39},{432,20,34},{444,18,44},{450,19,44}});
        }
        auto tag=[&](Part p,float x,float y,float end,const wchar_t* name){
            text.DrawSmallTextLineColor(name,x,y,93,color(p));
            text.DrawStroke(x,y+24,end,y+24,1,Color(0xced4c6,.48f));
        };
        tag(Part::Head,458,110,596,L"Голова");
        tag(Part::Torso,706,137,652,L"Торс");
        tag(Part::RightArm,452,199,546,L"Пр. рука");
        tag(Part::LeftArm,706,199,694,L"Лев. рука");
        tag(Part::RightLeg,452,349,577,L"Пр. нога");
        tag(Part::LeftLeg,706,349,663,L"Лев. нога");
        if(vitals->bleedingRate>0) text.DrawSmallTextLineColor(L"Кровотечение",668,74,132,red);
    }

    template<class ItemName, class Decode>
    void Draw(DWriteTextSystem& text, ECSRegistry& registry, Entity owner, float w, float h,
        ItemName itemName, Decode decode) const
    {
        const auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) return;
        const auto& storage = registry.Context<ContainerRegistry>();
        const auto& items = registry.Context<ItemRegistry>();
        const auto& defs = registry.Context<EquipmentRegistry>();
        const auto view = Current(*inv,storage);
        const auto* bag = view.bag;
        const Color ink(0xf0f1e9), muted(0xa6b1b1), accent(0xe6ca8b), teal(0xb6ceb3), edge(0xadb4aa,.28f);
        const Color base(0x111412,.91f), pane(0x101310,.71f), surface(0x444840,.80f), over(0x636b5d,.88f);
        const Color empty(0x101310,.55f), faint(0x93998f), red(0xff9383), dark(0x151916);
        text.DrawFilledRect(0,0,w,h,Color(0x090b09,.31f));
        const float scale = Scale(w,h);
        DWriteTextSystem::PanelTransform panel(text,scale,(w-Width*scale)/2,(h-Height*scale)/2);
        auto fill = [&](Rect r,Color c){text.DrawFilledRect(r.x,r.y,r.w,r.h,c);};
        auto line = [&](Rect r,Color c,float width=1){text.DrawRectOutline(r.x,r.y,r.w,r.h,width,c);};
        auto label = [&](float x,float y,float width,const std::wstring& str,Color c)
            {text.DrawSmallTextLineColor(str.c_str(),x,y,width,c);};
        auto n = [](auto v){return std::to_wstring(v);};
        auto button = [&](Rect r,const wchar_t* name,Color color,bool enabled=true,bool solid=false)
        {
            fill(r,!enabled ? empty : solid ? (Hover(r)?Color(0xffcf84):accent) : Hover(r)?over:surface);
            if (!solid && enabled) line(r,Hover(r)?color:edge);
            label(r.x+12,r.y+r.h/2-12,r.w-16,name,!enabled?faint:solid?dark:color);
        };
        auto read = [&](Loc loc) -> InventoryCell
        {
            const auto* cell = InventorySystem::ResolveLocation(registry,owner,loc);
            return cell ? *cell : InventoryCell{};
        };
        auto title = [&](InventoryCell cell)->std::wstring
        {
            if (cell.IsEmpty()) return L"Свободно";
            if (const auto* item=items.Get(cell.Item()))
            {
                if (const auto* def=defs.Get(item->definitionID)) return decode(def->name);
                return L"Предмет #" + n(item->definitionID);
            }
            return cell.Weapon()==INVALID_ENTITY ? L"Недоступно" : itemName(registry,cell.Weapon());
        };
        auto status = [&](InventoryCell cell)->std::wstring
        {
            if (const auto* weapon=registry.GetComponent<WeaponComponent>(cell.Weapon()))
                return n(weapon->ammoInMagazine)+L" / "+n(weapon->magazineSize)+L"    •    Запас "+n(weapon->reserveAmmo);
            if (const auto* item=items.Get(cell.Item()))
                return L"Прочн. "+n(int(item->durability*100))+L"%  •  Влага "+n(int(item->wetness*100))+L"%";
            return {};
        };
        auto art = [&](InventoryCell cell,float cx,float cy,float k,Color color)
        {
            if (const auto* weapon=registry.GetComponent<WeaponComponent>(cell.Weapon()))
                Gun(text,cx-50*k,cy-20*k,k,weapon->pistolPose,color);
            else
            {
                const auto* item=items.Get(cell.Item());
                const auto* def=item?defs.Get(item->definitionID):nullptr;
                Icon(text,def?def->slot:Slot::Count,cx-21*k,cy-21*k,1.32f*k,color);
            }
        };
        auto meter = [&](Rect r,float amount,Color c)
        {
            fill(r,edge);
            r.w *= std::clamp(amount,0.f,1.f);
            if (r.w>0) fill(r,c);
        };
        const auto held = read(Loc::Held());
        const auto focus = expected.IsEmpty() ? held : expected;
        auto frame = [&](Rect r,Loc loc,InventoryCell cell)
        {
            const bool chosen = selected==loc;
            const bool fit = loc.kind==Kind::Worn && !focus.IsEmpty() && !chosen &&
                InventorySystem::FitsSlot(registry,focus,loc.slot);
            fill(r,chosen ? Color(0x433622) : Hover(r)?over:fit?Color(0x384c39):cell.IsEmpty()?empty:surface);
            line(r,chosen?accent:Hover(r)?ink:fit?teal:edge,chosen?2.f:1.f);
            if (chosen || fit) fill({r.x,r.y,3,r.h},chosen?accent:teal);
        };
        auto header = [&](Rect r,const std::wstring& str)
        {
            fill(r,Color(0x171a17,.93f));
            fill({r.x,r.y,3,r.h},accent);
            label(r.x+13,r.y+5,r.w-16,str,ink);
        };
        auto condition = [&](Rect r,const InventoryCell& cell)
        {
            if (const auto* item=items.Get(cell.Item()))
                meter({r.x+5,r.y+r.h-5,r.w-10,3},item->durability,item->durability<.25f?red:teal);
        };
        fill({28,18,1098,34},pane);
        label(40,23,240,L"СНАРЯЖЕНИЕ   /   I",ink);
        label(434,23,382,L"ЛКМ   Перенести       ПКМ   Отменить",muted);
        label(854,23,265,L"Занято   "+n(inv->GetItemCount(storage))+L" / "+n(inv->Capacity(storage)),ink);
        button(CloseButton,L"Esc  ×",ink);
        header({28,67,366,34},L"РЯДОМ    "+n(nearby.size()));
        if(nearby.size()>5){
            button(NearBack,L"‹",ink);button(NearNext,L"›",ink);
            label(225,72,80,n(nearPage+1)+L"/"+n((nearby.size()+4)/5),muted);
        }
        fill({28,105,366,277},empty);
        if (nearby.empty()) label(43,119,330,L"В зоне доступа нет предметов",muted);
        for (std::size_t j=0;j+nearPage*5<nearby.size() && j<5;++j)
        {
            auto r=NearbyTile(j);
            const auto& entry=nearby[j+nearPage*5];
            fill(r,Hover(r)?over:pane);
            art(entry.cell,r.x+41,r.y+25,.68f,ink);
            label(r.x+87,r.y+4,265,title(entry.cell),ink);
            label(r.x+87,r.y+25,265,Hover(r)?L"ЛКМ   Подобрать":status(entry.cell),Hover(r)?accent:muted);
            condition(r,entry.cell);
        }
        header({28,396,366,34},L"ВЫБРАНО");
        fill({28,433,366,100},pane);
        if (!focus.IsEmpty()){
            art(focus,90,480,1.f,ink);
            label(154,452,230,title(focus),ink);
            label(154,481,230,status(focus),muted);
            condition({28,433,366,100},focus);
        } else {
            label(44,452,331,L"Выбери вещь или перетащи её",ink);
            label(44,482,331,L"1–3   Назначить быстрый доступ",muted);
        }
        button(Take,focus==held?L"Убрать из рук":L"Взять в руки",accent,!focus.IsEmpty(),true);
        button(Unlink,L"Снять привязку",ink,inv->IsValidSlot(inv->ShortcutFor(focus)));
        button(Drop,pendingDrop!=INVALID_ENTITY?L"Подтвердить?":L"На землю",red,
            focus.Weapon()!=INVALID_ENTITY || (!held.IsEmpty() && focus==held));
        fill({28,636,366,66},pane);
        label(41,644,342,message?message:dragging?L"Отпусти над слотом":
            !expected.IsEmpty()?L"Укажи место назначения":L"Вещи выбрасываются из рук",error?red:ink);
        label(41,669,342,L"Зелёный контур — подходящий слот",teal);

        header({846,67,366,34},L"ЭКИПИРОВКА");
        for (std::size_t j=0;j<std::size(Clothes);++j){
            auto r=Cloth(j);
            const auto loc=Loc::Worn(Clothes[j].slot);
            auto cell=read(loc);
            frame(r,loc,cell);
            Icon(text,loc.slot,r.x+18,r.y+4,1.04f,cell.IsEmpty()?faint:ink);
            label(r.x+4,r.y+35,64,std::array<const wchar_t*,13>{
                L"Голова",L"Лицо",L"Очки",L"Уши",L"Торс",L"Куртка",L"Броня",
                L"Жилет",L"Кисти",L"Пояс",L"Ноги",L"Обувь",L"Рюкзак"}[j],cell.IsEmpty()?muted:ink);
            condition(r,cell);
        }
        for (std::size_t j=0;j<std::size(Weapons);++j){
            auto r=Rack(j);
            const auto loc=Loc::Worn(Weapons[j].slot);
            auto cell=read(loc);
            frame(r,loc,cell);
            Gun(text,r.x+12,r.y+7,.89f,j==2,cell.IsEmpty()?faint:ink);
            label(r.x+116,r.y+3,244,Weapons[j].name,muted);
            label(r.x+116,r.y+24,244,cell.IsEmpty()?L"—":title(cell),ink);
        }
        header({846,472,278,34},bag?(bag->id==inv->pocketsID?std::wstring(L"Карманы"):decode(bag->name))+L"   "+n(bag->Used())+L"/"+n(bag->cells.size()):L"НЕТ КОНТЕЙНЕРА");
        button(Back,L"‹",ink,view.count>1);
        button(Next,L"›",ink,view.count>1);
        if (bag) for(std::size_t j=0;j<PageSize && view.start+j<bag->cells.size();++j){
            auto r=Tile(j);
            auto cell=bag->cells[view.start+j];
            frame(r,Loc::Cargo({bag->id,view.start+j}),cell);
            if(!cell.IsEmpty()) {
                art(cell,r.x+35,r.y+25,.63f,ink);
                condition(r,cell);
            }
        }
        if(view.count>1)label(846,737,360,L"Страница   "+n(page+1)+L" / "+n(view.count),ink);

        DrawCondition(text,registry.GetComponent<CharacterVitalsComponent>(owner));
        header({438,491,364,34},L"РУКИ");
        frame(Hand,Loc::Held(),held);
        if (!held.IsEmpty()){
            art(held,504,572,1.07f,ink);
            label(569,546,226,title(held),ink);
            label(569,572,226,status(held),muted);
            condition(Hand,held);
        } else {
            Icon(text,Slot::Hands,474,549,1.4f,muted);
            label(554,559,239,L"Свободны",ink);
        }
        for(std::size_t j=0;j<inv->SlotCount;++j){
            auto r=Key(j);
            auto cell=inv->shortcuts[j];
            bool active=!cell.IsEmpty() && cell==held;
            fill(r,Hover(r)?over:active?Color(0x614032,.9f):pane);
            line(r,active?accent:edge);
            label(r.x+6,r.y+1,24,n(j+1),ink);
            if(!cell.IsEmpty())art(cell,r.x+44,r.y+44,.8f,ink);
            condition(r,cell);
        }
        auto hovered=Hit(view);
        if (!dragging && hovered.kind!=Kind::None){
            const auto cell=read(hovered);
            if(!cell.IsEmpty()){
                Rect tip{(std::min)(mx+15,Width-295),(std::min)(my+15,Height-68),283,61};
                fill(tip,base);line(tip,edge);
                label(tip.x+9,tip.y+5,265,title(cell),ink);
                label(tip.x+9,tip.y+30,265,status(cell),teal);
            }
        }
        if (dragging && !expected.IsEmpty())
        {
            const Rect ghost{(std::min)(mx+14,Width-206),(std::min)(my+12,Height-48),200,42};
            fill(ghost,base); line(ghost,accent);
            label(ghost.x+10,ghost.y+9,180,title(expected),ink);
        }
    }
};
