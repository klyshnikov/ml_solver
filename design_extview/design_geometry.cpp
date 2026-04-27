#include "design_geometry.h"
#include <algorithm>

#include <QStringList>

#include <memory>
#include <stack>
#include <regex>
#include <unordered_set>

#include <sys/times.h>
#include <sys/stat.h>

#include "utils.h"

#include "lefdeftools/lef.h"
#include "lefdeftools/port.h"

#include "liboutputs/writer_interface.h"

#include "pattern2d/real_pattern_conf.h"
#include "fieldsolver2d/fieldsolver2d.h"
#include "pattern2d/conductorconf2d.h"
#include "geometry/numbered_rect.h"
#include "capacitance_solver.h"
#include "neighbor_context_builder.h"
#include "bem_fallback_solver.h"
#include "single_wire_pattern_rule.h"
#include "general_stack_pattern_rule.h"
#include "three_wires_pattern_rule.h"
#include "three_wires_ml_pattern_rule.h"
#include "one_wires_ml_pattern_rule.h"
#include "two_wires_left_ml_rattern_rule.h"
#include "two_wires_right_ml_pattern_rule.h"
#include "four_wires_left_ml_pattern_rule.h"
#include "four_wires_right_ml_pattern_rule.h"
#ifdef ENABLE_DEBUGGER
#include "scan_debug_collector.h"
#endif

#include "log/log.h"
//#define EXT_DEBUG_FILES // Сохраняем паттерн для отладки

// Строит PatternEngine в зависимости от типа технологического файла.
// MTF-файл → аналитические правила + BEM fallback.
// Иначе     → только BEM fallback.
static patterns::PatternEngine buildPatternEngine(const ::process* prc)
{
    std::vector<std::unique_ptr<patterns::IPatternRule>> rules;

    if (prc && prc->path().extension() == ".mtf") {
        LOG_INFO_F("Capacitance extraction: MTF tech file detected ('%s'), Pattern Engine enabled",
                   prc->path().filename().string().c_str());
        rules.push_back(std::make_unique<patterns::SingleWirePatternRule>());
        rules.push_back(std::make_unique<patterns::GeneralStackPatternRule>());
        rules.push_back(std::make_unique<patterns::ThreeWiresPatternRule>());
    } else {
        LOG_INFO("Capacitance extraction: no MTF tech file, using BEM fallback directly");
    }

    rules.push_back(std::make_unique<patterns::BemFallbackSolver>());
    return patterns::PatternEngine(std::move(rules));
}

// Строит PatternEngine только из BEM fallback.
// Используется для длинных проводников, где аналитические правила неприменимы.
static patterns::PatternEngine buildBemOnlyEngine()
{
    LOG_DEBUG("Capacitance extraction: BEM-only engine created for long conductors");
    std::vector<std::unique_ptr<patterns::IPatternRule>> rules;
    rules.push_back(std::make_unique<patterns::BemFallbackSolver>());
    return patterns::PatternEngine(std::move(rules));
}

static patterns::PatternEngine buildMlEngine()
{
    LOG_DEBUG("Capacitance extraction: use Ml engine");
    std::vector<std::unique_ptr<patterns::IPatternRule>> rules;

    rules.push_back(std::make_unique<patterns::OneWiresMlPatternRule>());
    rules.push_back(std::make_unique<patterns::TwoWiresLeftMlPatternRule>());
    rules.push_back(std::make_unique<patterns::TwoWiresRightMlPatternRule>());
    rules.push_back(std::make_unique<patterns::ThreeWiresMlPatternRule>());
    rules.push_back(std::make_unique<patterns::FourWiresLeftMlPatternRule>());
    rules.push_back(std::make_unique<patterns::FourWiresRightMlPatternRule>());
    //rules.push_back(std::make_unique<patterns::FiveWiresMlPatternRule>());

    rules.push_back(std::make_unique<patterns::BemFallbackSolver>());
    return patterns::PatternEngine(std::move(rules));
}

namespace {

struct via_pt
{
  TRecti rect;
  const TVia * via;
  int via_num;
  int ltop;
  int lbottom;
  int connect_top;
  int connect_bottom;
  double resistance;

  via_pt() : via_num(-1) { }
  via_pt(const TVec2i& in_pt,
         const TRectf& via_rect,
         int vian,
         const TVia * v,
         double res,
         int l_bot, int l_top)
    : via_num(vian), via(v),
      lbottom(l_bot), ltop(l_top),
      connect_top(-1),
      connect_bottom(-1), resistance(res)

  {
    rect = TRecti(in_pt.x + via_rect.left / 2,
                  in_pt.y + via_rect.bottom / 2,
                  in_pt.x + via_rect.right / 2,
                  in_pt.y + via_rect.top / 2);
  }


  TRecti get_via_rect() const
  {
    return rect;
  }

  bool has_layer(int ln) const { return ln == lbottom || ln == ltop ; }

};

static TVec2f i2f(const TVec2i& i)
{
  return TVec2f(i.x, i.y);
}

static TRecti decrease_rect(double s, const TRecti& r)
{
    TVec2i pt = r.center();
    int w2 = s  * r.width() / 2;
    int h2 = s  * r.height() / 2;
    return TRecti(pt.x - w2, pt.y - h2, pt.x + w2, pt.y + h2);
}

enum { UNKNOWN = 0, VIA, WIRE, PIN };

struct ObjectInfo
{
    int type;
    union
    {
        LGWire * wire;
        LGVia *  via;
        LGPinConnection * pin_connecton;
    };

    ObjectInfo() : type(UNKNOWN) { }
    ObjectInfo(LGWire * in_wire) : type(WIRE)
    {
        wire = in_wire;
    }

    ObjectInfo(LGVia *  in_via) : type(VIA)
    {
        via = in_via;
    }

    ObjectInfo(LGPinConnection * in_connecton)
        : type(PIN)
    {
        pin_connecton = in_connecton;
    }
};

struct WireConnect
{
    LGWire * wire;
    int id_connected_to;
    std :: set<int> connections;

    WireConnect() : wire(nullptr), id_connected_to(-1) { }
    WireConnect(LGWire * w) : wire(w), id_connected_to(-1) { }
};

static bool check_coliner_horizontal(TRecti r1, TRecti r2, TRecti& res_rect)
{
    r1.Normalize();
    r2.Normalize();
    if(r1.bottom == r2.bottom && r1.top == r2.top)
    {
        res_rect.left = std :: min(r1.left, r2.left);
        res_rect.right = std :: max(r1.right, r2.right);
        res_rect.top = r1.top;
        res_rect.bottom = r1.bottom;
        return true;
    }
    return false;
}

static bool check_coliner_vertical(TRecti r1, TRecti r2, TRecti& res_rect)
{
    r1.Normalize();
    r2.Normalize();
    if(r1.left == r2.left && r1.right == r2.right)
    {
        res_rect.bottom = std :: min(r1.bottom, r2.bottom);
        res_rect.top = std :: max(r1.top, r2.top);
        res_rect.left = r1.left;
        res_rect.right = r1.right;
        return true;
    }
    return false;
}

static void MergeWireConnect(std :: vector<WireConnect> & wc, int i, int j, const TRecti res_rect)
{
    int cur_i = i, cur_j = j;
    while(wc[cur_i].id_connected_to >= 0)
        cur_i = wc[cur_i].id_connected_to;

    while(wc[cur_j].id_connected_to >= 0)
        cur_j = wc[cur_j].id_connected_to;

    if(cur_i == cur_j)
        return ;

    WireConnect & wci(wc[cur_i]);
    WireConnect & wcj(wc[cur_j]);
    wci.connections.insert(cur_j);
    //wci.connections.insert(wcj.connections.begin(), wcj.connections.end());
    for(auto cj : wcj.connections)
    {
        if(cj != cur_i)
        {
            wci.connections.insert(cj);
        }
    }
    delete wcj.wire;
    wci.wire->rect = res_rect;

    wcj.wire = wci.wire;
    wcj.id_connected_to = cur_i;


    for(auto c : wcj.connections)
    {
        WireConnect & wcc(wc[c]);
        if(c != cur_i)
        {
            wcc.id_connected_to = cur_i;
            wcc.wire = wci.wire;
        }
    }
}

static int get_coord_rect(const TRecti& wire, const TRecti& con)
{
    int v;
    if(wire.height() > wire.width())
    {
        // вертикальный
        v = con.center().y - wire.bottom;
    }
    else
    {
        // горизонтальный
        v = con.center().x - wire.left;
    }
    return v;
}

static void connect_wire2wire(LGWire* wire1, LGWire * wire2, const TRecti& ipart, const TLayer * layer, int hash)
{
    LGConnection c1;
    c1.con_rect = ipart;
    c1.type = LGCON_WIRE;
    c1.wire = wire2;
    c1.layer = layer;
    c1.coord = get_coord_rect(wire1->rect, c1.con_rect);
    c1.connection_hash = hash;
    wire1->connections.push_back(c1);

    LGConnection c2;
    c2.con_rect = ipart;
    c2.type = LGCON_WIRE;
    c2.wire = wire1;
    c2.layer = layer;
    c2.coord = get_coord_rect(wire2->rect, c2.con_rect);
    c2.connection_hash = hash;
    wire2->connections.push_back(c2);
}

static void connect_via2via(LGVia* via1, LGVia* via2, const TRecti& ipart, const TLayer * layer, int hash)
{
    LGConnection c1;
    c1.con_rect = ipart;
    c1.type = LGCON_VIA;
    c1.via = via2;
    c1.layer = layer;
    c1.connection_hash = hash;
    via1->connections.push_back(c1);

    LGConnection c2;
    c2.con_rect = ipart;
    c2.type = LGCON_VIA;
    c2.via = via1;
    c2.layer = layer;
    c2.connection_hash = hash;
    via2->connections.push_back(c2);
}

static void connect_wire2connection(LGWire* wire1, LGPinConnection * con,
                                    const TRecti& ipart, const TLayer * layer, int hash)
{
    LGConnection c1;
    c1.con_rect = ipart;
    c1.type = con->type;
    c1.port_connection = con;
    c1.layer = layer;
    c1.coord = get_coord_rect(wire1->rect, ipart);
    c1.connection_hash = hash;
    wire1->connections.push_back(c1);

    LGConnection c2;
    c2.con_rect = ipart;
    c2.type = LGCON_WIRE;
    c2.wire = wire1;
    c2.layer = layer;
    c2.connection_hash = hash;
    con->cons.push_back(c2);
}

static void connect_via2connection(LGVia* via1, LGPinConnection * con,
                                   const TRecti& ipart, const TLayer * layer, int hash)
{
    LGConnection c1;
    c1.con_rect = ipart;
    c1.type = con->type;
    c1.port_connection = con;
    c1.connection_hash = hash;
    c1.layer = layer;
    via1->connections.push_back(c1);

    LGConnection c2;
    c2.con_rect = ipart;
    c2.type = LGCON_VIA;
    c2.via = via1;
    c2.layer = layer;
    c2.connection_hash = hash;
    con->cons.push_back(c2);
}

static void connect_wire2via(LGWire* wire, LGVia * via, const TRecti& ipart,  const TLayer * layer, int hash)
{
    LGConnection c1;
    c1.con_rect = ipart;
    c1.type = LGCON_VIA;
    c1.via = via;
    c1.layer = layer;
    c1.coord = get_coord_rect(wire->rect, ipart);
    c1.connection_hash = hash;
    wire->connections.push_back(c1);

    LGConnection c2;
    c2.con_rect = ipart;
    c2.wire = wire;
    c2.type = LGCON_WIRE;
    c2.layer = layer;
    c2.connection_hash = hash;
    via->connections.push_back(c2);
}

static void disconnect_wire2conductor(LGConductor* cond, std :: set<int>& con_num)
{
    std :: vector<LGConnection> oth_con2;
    for(int cn = 0; cn < cond->connections.size(); cn++)
    {
        LGConnection& c1(cond->connections[cn]);
        if(con_num.find(cn) != con_num.end())
        {
            int hn = c1.connection_hash;
            if(c1.is_conductor())
            {
              LGConductor * cond2 =c1.get_conductor();
              std :: vector<LGConnection> oth_con;

              for(auto & c : cond2->connections)
              {
                if(c.connection_hash != hn)
                    oth_con.push_back(c);
              }
              cond2->connections.swap(oth_con);
              oth_con.clear();
            }
            else if(c1.is_real_port())
            {
               LGPinConnection * pin2 =c1.port_connection;
               std :: vector<LGConnection> oth_con;

               for(auto & c : pin2->cons)
               {
                 if(c.connection_hash != hn)
                        oth_con.push_back(c);
               }
               pin2->cons.swap(oth_con);
               oth_con.clear();
            }
        }
        else
          oth_con2.push_back(c1);
    }

    cond->connections.swap(oth_con2);
}

static void disconnect_wire2conductor(LGConductor* cond, int con_hash)
{
    std :: vector<LGConnection> oth_con2;
    bool found = false;
    for(int cn = 0; cn < cond->connections.size(); cn++)
    {
        LGConnection& c1(cond->connections[cn]);
        if(c1.connection_hash != con_hash)
            oth_con2.push_back(c1);
        else
            found = true;
    }

    if(!found)
    {
        std :: cerr << "Net ['"<< cond->net->name_ << "']:Disconnected hash " << con_hash << " was not found!" << std :: endl;
    }
    else
      cond->connections.swap(oth_con2);
}

static void disconnect_wire2port(LGPinConnection* pc, int con_hash)
{
    std :: vector<LGConnection> oth_con2;
    for(int cn = 0; cn < pc->cons.size(); cn++)
    {
        LGConnection& c1(pc->cons[cn]);
        if(c1.connection_hash != con_hash)
            oth_con2.push_back(c1);
    }

    pc->cons.swap(oth_con2);
}

static void disconnect_from_wire(const LGConnection& c)
{
    if(c.is_wire())
        disconnect_wire2conductor(c.wire, c.connection_hash);
    else if(c.is_via())
        disconnect_wire2conductor(c.via, c.connection_hash);
    else if(c.is_port())
        disconnect_wire2port(c.port_connection, c.connection_hash);
}

static void disconnect_port2conductor(LGPinConnection* port, LGConductor* cond)
{
    std :: vector<LGConnection> oth_con2;
    for(int cn = 0; cn < cond->connections.size(); cn++)
    {
        LGConnection& c1(cond->connections[cn]);
        if(c1.is_port() && c1.port_connection == port)
        {
            int hn = c1.connection_hash;
            std :: vector<LGConnection> oth_con;

            for(auto & c : port->cons)
            {
                if(c.connection_hash != hn)
                    oth_con.push_back(c);
            }
            port->cons.swap(oth_con);
            oth_con.clear();
        }
        else
            oth_con2.push_back(c1);
    }

    cond->connections.swap(oth_con2);
}

static void disconnect_conductor2conductor(LGConductor* cond, LGConductor* cond2)
{
    std :: vector<LGConnection> oth_con2;
    for(int cn = 0; cn < cond->connections.size(); cn++)
    {
        LGConnection& c1(cond->connections[cn]);
        if(c1.get_conductor() == cond2)
        {
            int hn = c1.connection_hash;
            std :: vector<LGConnection> oth_con;

            for(auto & c : cond2->connections)
            {
                if(c.connection_hash != hn)
                    oth_con.push_back(c);
            }
            cond2->connections.swap(oth_con);
            oth_con.clear();
        }
        else
            oth_con2.push_back(c1);
    }

    cond->connections.swap(oth_con2);
}

static void disconnect_connection2connection(LGConnection& con1, LGConnection& con2)
{
    if(con1.is_port())
    {
        if(con2.is_port())
        {
            std :: cerr << "Port2Port is not possible!" << std :: endl;
            return;
        }

        LGPinConnection * pc = con1.port_connection;
        LGConductor * cond = con2.get_conductor();

        disconnect_port2conductor(pc, cond);
    }
    else if(con2.is_port())
    {
        LGPinConnection * pc = con2.port_connection;
        LGConductor * cond = con1.get_conductor();

        disconnect_port2conductor(pc, cond);
    }
    else
        disconnect_conductor2conductor(con1.get_conductor(), con2.get_conductor());
}

static void connect_port(LGPinConnection * p, const LGConnection& c, int hash)
{
    if(c.is_via())
        connect_via2connection(c.via, p, c.con_rect, c.layer, hash);
    else if(c.is_wire())
        connect_wire2connection(c.wire, p, c.con_rect, c.layer, hash);
    else if(c.is_port())
    {
        std :: cerr << "[Error]: Try to connect port2port: " << p->get_info() << " to " << c.port_connection->get_info() << std :: endl;
    }
}

static void connect_conductor2connection(LGConductor * lgc, LGPinConnection * con,
                                         const TRecti& ipart, const TLayer * layer, int hash)
{
    if(lgc->is_via())
    {
        LGVia * v = static_cast<LGVia*>(lgc);
        connect_via2connection(v, con, ipart, layer, hash);
    }
    else
    {
        LGWire * w = static_cast<LGWire*>(lgc);
        connect_wire2connection(w, con, ipart, layer, hash);
    }
}

static void connect_wire(LGWire * w, const LGConnection& c, int hash)
{
    if(c.is_wire())
        connect_wire2wire(w, c.wire, c.con_rect, c.layer, hash);
    else if(c.is_via())
        connect_wire2via(w, c.via, c.con_rect, c.layer, hash);
    else if(c.is_port())
        connect_wire2connection(w, c.port_connection, c.con_rect, c.layer, hash);
}

// this seams better than isRectVert
bool isConductorVertical(TRecti & con_rect, TRecti & con_rect_next)
{
    TVec2i center = con_rect.center();
    TVec2i center_next = con_rect_next.center();
    unsigned dX = abs(center.x - center_next.x);
    unsigned dY = abs(center.y - center_next.y);
    return dY > dX;
}

bool isRectVert(TRecti & rect)
{
    return abs(rect.right - rect.left) < abs(rect.top - rect.bottom);
}

bool isRectVert(TRecti & rect, TRecti & con_rect)
{
    // the most remote wire edge from connection defines vertical or horisontal
    long dLeft   = abs(rect.left   - con_rect.left);
    long dBottom = abs(rect.bottom - con_rect.bottom);
    long dRight  = abs(rect.right  - con_rect.right);
    long dTop    = abs(rect.top    - con_rect.top);
    long vert = abs(dTop - dBottom);
    long hori = abs(dRight - dLeft);

//    std::cout << "    isVert Dabs=(" << dLeft << " " << dBottom << " " << dRight << " " << dTop
//              << ") vert,hori=(" << vert << " " << hori << ")" << std::endl;

    return vert > hori;
}

void addConductorToProfileMap(std::map<int, MetalProfile>&  lmp,
                              int                           layerNum,
                              LGConductor*                  c,
                              int                           low,
                              int                           up)
{
    const auto & mp = lmp.find(layerNum);
    if(mp != lmp.end())
    {
        mp->second.add(c, low, up);
    }
    else
    {
        MetalProfile mpTmp;
        mpTmp.add(c, low, up);
        lmp[layerNum] = mpTmp;
    }
}

clock_t g_startTime = 0;
clock_t g_endTime = 0;

inline double getTime(bool reset = false)
{
    static tms tmsbuf;
    static bool first = true;
    if(reset)
        first = true;
    if(first) {
        g_startTime = times(&tmsbuf);
        first = false;
    }
    g_endTime = times(&tmsbuf);
    return (double)(g_endTime - g_startTime) / sysconf(_SC_CLK_TCK);
}

void getHash(unsigned long & curHash, int layer, int coord1, int coord2)
{
    curHash += (curHash << 4) + static_cast<unsigned long>(abs(layer));
    curHash += (curHash << 4) + static_cast<unsigned long>(abs(coord1));
    curHash += (curHash << 4) + static_cast<unsigned long>(abs(coord2));
}

bool compareBottom (LGConductor* c1, LGConductor* c2)
{
    return (c1->get_rect().bottom < c2->get_rect().bottom);
}

bool compareLeft (LGConductor* c1, LGConductor* c2)
{
    return (c1->get_rect().left < c2->get_rect().left);
}

const TNet* getNetByName(const std::string& netName, const std::map<const TNet*, std::vector<LGPinConnection*>> netPinMap) {
    for (const auto& [net, pinConnectors] : netPinMap) {
        if (net->name_ == netName) {
            return net;
        }
    }
    return nullptr;
}

std::vector<std::string> netsForPattern(const std::string& pattern, const std::map<const TNet*, std::vector<LGPinConnection*>> netPinMap) {
    std::set<std::string> result;

    try {
        for (const auto& [net, pinConnectors] : netPinMap) {
            if (utils::wildcardMatch(pattern, net->name_))
                result.insert(net->name_);
        }
    } catch (const std::regex_error& e) {
        LOG_WARN_F("invalid regex pattern: '%s', using exact match", pattern.c_str());
        for (const auto& [net, pinConnectors] : netPinMap) {
            if (net->name_ == pattern) {
                result.insert(net->name_);
            }
        }
    }

    return {result.begin(), result.end()};
}

std::vector<std::string> extractNetsNames(const std::string& str, const std::map<const TNet *, std::vector<LGPinConnection *>> netPinMap,char delimiter = ',') {
    std::vector<std::string> tokens;
    for (const QString& token : QString::fromStdString(str).split(delimiter)) {
        tokens.push_back(token.simplified().toStdString());
    }

    std::set<std::string> nets;

    for (const std::string& token : tokens) {
        auto matchedNets = netsForPattern(token, netPinMap);
        nets.insert(matchedNets.begin(), matchedNets.end());
    }

    return {nets.begin(), nets.end()};
}

} //namespace

DesignGeometry :: DesignGeometry(const Def * pdef,
                                 const process * pprc)
  : def(pdef),
    prc(pprc),
    num_unsegment_wires(0),
    num_unsegment_vias(0),
    computeSimpleRes(false),
    agressor_net(0),
    wireBoundary(0, 0, 0, 0),
    halo(0),
    haloD(.0),
    // patCnt(0),  // COMMENTED OUT: Unused variable
    techHelper_(this)
{
    const size_t size = 1024;
    char buf[size];
    if (getcwd(buf, size) != NULL) {
        cwd = buf;
    }

    LOG_DEBUG_F("current directory: '%s'", cwd.c_str());
    //computeSimpleRes = true; // uncomment to get R with simple square cut resistance by l/w formula by walk through LGConductors
}

bool DesignGeometry :: construct_geometry()
{
    // Инициализируем m_layer_geometry
    m_layer_geometry.resize(prc->get_conductors_size());
    for (int i = 0; i < m_layer_geometry.size(); i++) {
        m_layer_geometry[i].layer_num = i;
    }
    const size_t totalIterationCount = def->get_net_map().size() + def->get_special_net_map().size();
    
    auto & nmap = def->get_net_map();
    int net_nums = nmap.size();
    int nn = 0;
    int prc = 0;
    std :: cout << "Compute connectivity: " ;
    for(auto & pn : nmap)
    {
        if(!DoNetGeometry(pn.second))
        {
            std :: cerr << "[DesignGeometry ERROR] Geometry for Net '"
                       << pn.first << "' incomplete. construct_geometry() failed." << std :: endl;
            return false;
        }
        nn++;
        if (cancelRequested_.load(std::memory_order_relaxed))
        {
            return false;  // Досрочный выход — инициирован из главного потока
        }
        if (onProgress_)
        {
            onProgress_(nn, totalIterationCount);
        }
        double pr = nn * (100.0 / net_nums);
        if(pr - prc >= 5)
          {
            prc = pr;
            if(prc == 100)
              std :: cout << "100%." << std :: endl;
            else
              std :: cout << prc << "% ";

            std :: cout.flush();
          }
    }

    size_t i = nn;
    auto & snmap = def->get_special_net_map();
    for(auto & pn : snmap)
    {
        if(!DoNetGeometry(pn.second))
        {
            std :: cerr << "[DesignGeometry ERROR] Geometry for Special Net '"
                       << pn.first << "' incomplete. construct_geometry() failed." << std :: endl;
            return false;
        }
        if (cancelRequested_.load(std::memory_order_relaxed))
        {
            return false;  // Досрочный выход — инициирован из главного потока
        }
        if (onProgress_)
        {
            onProgress_(++i, totalIterationCount);
        }
    }

    return construct_segments();
}

bool DesignGeometry :: construct_segments_net(const TNet * net)
{
    if(net->use_ == NetUse::power || net->use_ == NetUse::ground)
    {

    }
    else
    {
        std :: map<LGPinConnection*, int, LGPinConnectionPtrComparator> real_pin_cons;
        std :: set<LGPinConnection*> virt_pins_visited;

        for(size_t nn = 0; nn < net->connections_.size(); nn++)
        {
            const TConnection * cc (net->connections_[nn]);

            auto it = pin_con_by_defcon.find(cc);
            if(it == pin_con_by_defcon.end())
            {
                std :: cerr << "Net: '"<< net->name_ << "' pin for connection " << cc->name_;
                if(cc->component_ && cc->int_pin_)
                {
                    std :: cerr << " component " << cc->component_->name_ << " pin " << cc->int_pin_->name();
                }
                else if(cc->ext_pin_)
                {
                    std :: cerr << " ext pin " << cc->ext_pin_->name_;
                }
                std :: cerr << " is not found!" << std :: endl;
                return false;
            }
            else
            {
                real_pin_cons[it->second] = it->second->cons.size();
            }
        }

        bool unvisited_ports = false;
        std :: set<LGConductor*> visit_conds;
        do
        {
            unvisited_ports = false;
            LGPinConnection * port = 0;
            for(auto & p : real_pin_cons)
                if(p.second > 0)
                {
                    p.second--;
                    port = p.first;
                    unvisited_ports = true;
                    break;
                }

            if(unvisited_ports)
            {
                std :: stack<std :: pair<LGPinConnection * , LGConnection> > constack;
                for(size_t q(0); q < port->cons.size(); q++)
                {
                    LGConnection& con_cur = port->cons[q];
                    if(con_cur.get_conductor()->segment_num < 0)
                        constack.push(std :: pair<LGPinConnection * ,
                                                 LGConnection>(port, port->cons[q]));
                }

                while(!constack.empty())
                {
                    LGConnection c(constack.top().second);
                    port = constack.top().first;
                    constack.pop();

                    if(!c.is_port() && (visit_conds.find(c.get_conductor()) != visit_conds.end()))
                    {
                        continue;
                    }

                    std :: list<LGConductor*> conds;
                    while(!c.is_port())
                    {
                        LGConductor * cond = c.get_conductor();
                        if(visit_conds.find(cond) != visit_conds.end())
                        {
                            std :: cerr << "NET['" << net->name_ << "'] port ['" <<
                                port->get_info() << "'] Cycle in extracted connectivity found. Stop this branch."
                                        << std :: endl;

                            if(cond->is_wire())
                            {
                                LGWire * w = dynamic_cast<LGWire *>(cond);
                                std :: cerr << "Wire (" << w->rect << ") in layer "
                                            << w->layer->name() << " was visited twice"
                                            << std :: endl;
                            }
                            else
                            {
                                LGVia * v = dynamic_cast<LGVia *>(cond);
                                std :: cerr << "Via '" << v->via->name() << "' was visited twice."
                                           << std :: endl;
                            }

                            break;

                        }
                        else
                          visit_conds.insert(cond);

                        conds.push_back(cond);
                        const LGConnection * con = cond->get_next_connection(c.connection_hash);
                        if(con)
                        {
                            c = *con;
                        }
                        else
                          break;
                    }

                    if(c.is_port())
                    {
                        if(c.is_real_port())
                        {
                            real_pin_cons[c.port_connection]--;
                        }
                        // проверяем существует ли такая пара портов
                        PortPair pp(port, c.port_connection, net->id_);
                        auto it = segment_map.find(pp);
                        if(it != segment_map.end())
                        {
                            // Параллельный путь между теми же двумя портами — вставляем
                            // виртуальный пин-прокси, чтобы разбить его на два уникальных сегмента.
                            // Сегмент 1: port → vpin_con (несёт все проводники conds)
                            // Сегмент 2: vpin_con → c.port_connection (нулевое сопротивление)
                            LGVirtualPin * vpin = new LGVirtualPin();
                            vpin->rect  = c.port_connection->get_rect();
                            {
                                LGWire * last_wire = conds.empty() ? nullptr : dynamic_cast<LGWire*>(conds.back());
                                vpin->layer = last_wire ? last_wire->layer : nullptr;
                            }
                            vpin->net   = net;
                            std :: stringstream ss;
                            ss << net->name_ << "#par" << segments.size();
                            vpin->name = ss.str();
                            virtual_pins.push_back(vpin);

                            LGPinConnection * vpin_con = new LGPinConnection(vpin);
                            connections.push_back(vpin_con);

                            // Заполняем cons чтобы downstream-код (SPEF/DSPF writer) мог
                            // получить имя узла через con->cons.back().get_name()
                            if(!conds.empty())
                            {
                                LGConnection lc;
                                lc.wire = dynamic_cast<LGWire*>(conds.back());
                                if(lc.wire)
                                {
                                    lc.type = LGCON_WIRE;
                                }
                                else
                                {
                                    lc.type = LGCON_VIA;
                                    lc.via  = dynamic_cast<LGVia*>(conds.back());
                                }
                                lc.con_rect        = vpin->rect;
                                lc.connection_hash = c.connection_hash;
                                vpin_con->cons.push_back(lc);
                            }

                            // Сегмент 1: port → vpin_con
                            PortPair pp1(port, vpin_con, net->id_);
                            int seg1 = segments.size() + 1;
                            segments.push_back(pp1);
                            segment_map[pp1] = seg1;
                            segment2net.insert(std :: make_pair(seg1, net->id_));
                            for(auto t : conds)
                                t->segment_num = seg1;
                            conds.clear();

                            // Сегмент 2: vpin_con → c.port_connection (нет проводников)
                            PortPair pp2(vpin_con, c.port_connection, net->id_);
                            int seg2 = segments.size() + 1;
                            segments.push_back(pp2);
                            segment_map[pp2] = seg2;
                            segment2net.insert(std :: make_pair(seg2, net->id_));
                        }
                        else
                        {
                            int seg_num = segments.size() + 1;
                            segments.push_back(pp);
                            segment_map[pp] = seg_num;
                            segment2net.insert(std::make_pair(seg_num, net->id_));
                            for(auto t : conds)
                            {
                                t->segment_num = seg_num;
                            }
                            conds.clear();
                        }

                        if(c.is_virtual_pin())
                        {
                            port = c.port_connection;
                            if(virt_pins_visited.find(port) == virt_pins_visited.end())
                            {
                                for(size_t sp(0); sp < port->cons.size(); sp++)
                                {
                                    const LGConnection& cur_con(port->cons[sp]);
                                    if(cur_con.connection_hash != c.connection_hash)
                                        constack.push(std :: pair<LGPinConnection * , LGConnection>(port, cur_con));
                                }
                                virt_pins_visited.insert(port);
                            }
                        }
                    }
                }
            }
        }
        while(unvisited_ports);
    }

    return true;
}

bool DesignGeometry :: construct_segments()
{
    computed_resistance.clear();
    auto & nmap = def->get_net_map();

    int net_nums = nmap.size();
    int nn = 0;
    int prc = 0;
    std :: cout << "Constructing segments regular nets: " ;

    for(auto & pn : nmap)
    {
        if(!construct_segments_net(pn.second))
        {
            std :: cerr << "[DesignGeometry ERROR] Geometry for Net '"
                       << pn.first << "' incomplete. construct_segments() failed." << std :: endl;
            return false;
        }

        nn++;
        double pr = nn * (100.0 / net_nums);
        if(pr - prc >= 5)
          {
            prc = pr;
            if(prc == 100)
              std :: cout << "100%." << std :: endl;
            else
              std :: cout << prc << "% ";

            std :: cout.flush();
          }
    }

    auto & smap = def->get_special_net_map();

    net_nums = smap.size();
    nn = 0;
    prc = 0;
    std :: cout << "Constructing segments special nets: " ;
    for(auto & pn : smap)
    {
        if(!construct_segments_net(pn.second))
        {
            std :: cerr << "[DesignGeometry ERROR] Geometry for Special Net '"
                       << pn.first << "' incomplete. construct_segments() failed." << std :: endl;
            return false;
        }

        nn++;
        double pr = nn * (100.0 / net_nums);
        if(pr - prc >= 5)
          {
            prc = pr;
            if(prc == 100)
              std :: cout << "100%." << std :: endl;
            else
              std :: cout << prc << "% ";

            std :: cout.flush();
          }
    }

    // Посчитаем не притянутые курски металла и вии
    num_unsegment_wires = 0;
    int mult_wire = 0;
    int mult_via = 0;
    for(auto & w : design_wires)
    {
        if(w->net->use_ == NetUse::power ||
            w->net->use_ == NetUse::ground)
            continue;

        if(w->connections.size() > 2)
        {
            mult_wire++;
            //std :: cerr << "Wire has " << w->connections.size() << " connections!" << std :: endl;
        }

        if(w->segment_num < 0)
            num_unsegment_wires++;
    }

    std :: cerr << "Mult wire: " << mult_wire << std :: endl;
    std :: cerr << "Num unsegment wires : " << num_unsegment_wires << std :: endl;

    // Посчитаем не притянутые курски металла и вии
    num_unsegment_vias = 0;
    for(auto & v : design_vias)
    {
        if(v->net->use_ == NetUse::power ||
            v->net->use_ == NetUse::ground)
            continue;

        if(v->connections.size() > 2)
        {
            mult_via++;
            //std :: cerr << "Wire has " << w->connections.size() << " connections!" << std :: endl;
        }

        if(v->segment_num < 0)
            num_unsegment_vias++;
    }

    // Set 0 for ground net
    std::multimap<int,int>::iterator it = segment2net.find(0);
    if(it == segment2net.end())
        segment2net.insert(std::make_pair(0, 0));

    std :: cerr << "Num unsegment vias : " << num_unsegment_vias << std :: endl;
    std :: cerr << "Mult via: " << mult_via << std :: endl;

    return true;
}

// ============================================================================
// TechHelper - реализация методов
// ============================================================================

std::string DesignGeometry::TechHelper::techLayerName(const std::string& lefLayerName) const noexcept
{
    // Если маппинг не настроен, используем LEF имя напрямую как tech имя
    // Это позволяет работать без явного маппинга когда имена совпадают
    if (!parent_->optLayerMap_.has_value())
        return lefLayerName;

    auto it = parent_->optLayerMap_->find(lefLayerName);
    if (it != parent_->optLayerMap_->end()) {
        return it->second;
    }

    LOG_WARN_F("LEF layer '%s' not found in layer mapping", lefLayerName.c_str());
    return "";
}

int DesignGeometry::TechHelper::conductorLayerIndex(const std::string& lefLayerName) const noexcept
{
    auto layerName = techLayerName(lefLayerName);
    return layerName.empty() ? -1 : parent_->prc->get_conductor_num(layerName);
}

int DesignGeometry::TechHelper::conductorLayerIndex(std::size_t lefLayerIndex) const noexcept
{
    const TLayer* lefLayer = parent_->def->get_lef()->layers().get(lefLayerIndex);
    return lefLayer ? conductorLayerIndex(lefLayer->name()) : -1;
}

void DesignGeometry :: addConductorWithCoord(const TRecti_cond& tri, int layer, ConductorPurpose purpose)
{
    // ВСЕГДА добавляем в структуры связности
    // Используются для поиска соединений провод-провод, провод-via, провод-пин
    design_conductors_x[tri.left].push_back(tri);
    design_conductors_y[tri.bottom].push_back(tri);

    all_geometry_x_[tri.left].insert(layer);
    all_geometry_x_[tri.right].insert(layer);
    all_geometry_y_[tri.bottom].insert(layer);
    all_geometry_y_[tri.top].insert(layer);
    
    // Условно добавляем в field solver в зависимости от назначения
    // Геометрия пинов (CONNECTIVITY_ONLY) НЕ должна участвовать в field solver,
    // чтобы избежать создания некорректных индексов в BEM solver, приводящих к краху SPEF/DSPF
    if(purpose == ConductorPurpose::CONNECTIVITY_AND_FIELDSOLVER) {
        m_layer_geometry[layer].addConductorWithCoord(tri);
    }
}

int layer_geometry :: findX(int xc) const
{
  auto it = std :: lower_bound(Xs.begin(), Xs.end(), xc);
  if(it != Xs.end())
  {
    return it - Xs.begin();
  }
  return -1;
}

int layer_geometry :: findlessorequalX(int xc) const
{
  auto it = std :: lower_bound(Xs.begin(), Xs.end(), xc);
  if(it != Xs.end())
  {
    if(*it != xc)
    {
      return it - Xs.begin() - 1;
    }

    return it - Xs.begin();
  }
  return -1;
}

int layer_geometry :: findlessorequalY(int yc) const
{
  auto it = std :: lower_bound(Ys.begin(), Ys.end(), yc);
  if(it != Ys.end())
  {
    if(*it != yc)
    {
      return it - Ys.begin() - 1;
    }

    return it - Ys.begin();
  }
  return -1;
}


int layer_geometry :: findgreaterorequalX(int xc) const
{
  auto it = std :: upper_bound(Xs.begin(), Xs.end(), xc);
  if(it != Xs.end())
  {
    return it - Xs.begin();
  }
  return Xs.size();
}

int layer_geometry :: findgreaterorequalY(int yc) const
{
  auto it = std :: upper_bound(Ys.begin(), Ys.end(), yc);
  if(it != Ys.end())
  {
    return it - Ys.begin();
  }
  return Ys.size();
}

int layer_geometry :: findY(int yc) const
{
  auto it = std :: lower_bound(Ys.begin(), Ys.end(), yc);
  if(it != Ys.end())
  {
    return it - Ys.begin();
  }
  return -1;
}

void layer_geometry :: move_to_coord(int curCoord)
{
    if(is_empty())
        return;

    auto cit = cur_iter;
    
    // FIX: При первом вызове (coord_num == 0) начинаем с cur_iter (включая первый элемент),
    // иначе начинаем со следующего элемента (cur_iter + 1)
    // Это исправляет баг когда проводники, начинающиеся на первой координате, не попадают в status_line
    if(coord_num > 0) {
        cit++;
    }
    
    if(is_vertical)
      {
        while(cit != x_coords.end() && cit->first <= curCoord)
        {
            // удаляем закончившуюся геометрию
            for(auto g : cit->second.ends)
            {
                int i_beg = findY(g->bottom);
                int i_end = findY(g->top);
                for(int i(i_beg); i < i_end; i++)
                  {
                    status_line[i].erase(g->cond);
                  }
            }

            // вставляем начинающуюся геометрию
            for(auto g : cit->second.begs)
            {
                int i_beg = findY(g->bottom);
                int i_end = findY(g->top);
                for(int i(i_beg); i < i_end; i++)
                  {
                    status_line[i].insert(g->cond);
                  }
            }
            coord_num++;
            cur_iter = cit;
            cit++;
            change_profile = true;
        }
      }
    else
      {
        while(cit != y_coords.end() && cit->first <= curCoord)
        {
            // удаляем закончившуюся геометрию
            for(auto g : cit->second.ends)
            {
                int i_beg = findX(g->left);
                int i_end = findX(g->right);
                for(int i(i_beg); i < i_end; i++)
                  {
                    status_line[i].erase(g->cond);
                  }
            }

            // вставляем начинающуюся геометрию
            for(auto g : cit->second.begs)
            {
                int i_beg = findX(g->left);
                int i_end = findX(g->right);
                for(int i(i_beg); i < i_end; i++)
                  {
                    status_line[i].insert(g->cond);
                  }
            }
            coord_num++;
            cur_iter = cit;
            cit++;
            change_profile = true;
        }
      }
}


void layer_geometry :: fill_conductors(const Def& df, int segments_size)
{
    if(change_profile)
    {
        conductors.clear();
        pt_conductors.clear();

        double mul = 1.0 / df.get_dbu();
        bool is_cond = false;
        int  cur_net_num = -1;
        int  segement_num = -1;
        int start_coord;
        LGConductor * lgc = 0;

        for(size_t q(0); q < status_line.size(); q++)
        {
          if(!status_line[q].empty())
          {
              if(is_cond)
              {
                  // проверяем на совпадение номера цепи - иначе пишем предупреждение!
                  for(auto& c : status_line[q])
                  {
                    if(c->is_wire())
                      lgc = c;

                    if(c->net->id_ != cur_net_num)
                    {
                        TRecti problem_rect;
                        if(is_vertical)
                        {
                            problem_rect = TRecti(cur_iter->first, Ys[q], cur_iter->first + 10, Ys[q + 1]);
                        }
                        else
                        {
                            problem_rect = TRecti(Xs[q], cur_iter->first, Xs[q + 1], cur_iter->first + 10);
                        }
                        std :: cerr << "[WARNING] Nets '" << c->net->name_  << "' and '" <<
                                       df.get_net_name_by_id(cur_net_num) << "' seems to be shorted at rect "
                                    << problem_rect << std :: endl;
                    }
                  }
              }
              else
              {
                  start_coord = (*sl_coord)[q];
                  is_cond = true;
                  std :: set<LGConductor*> :: iterator it = status_line[q].begin();
                  cur_net_num = (*it)->net->id_;
                  lgc = *it;
                  it++;
                  for(; it != status_line[q].end(); it++)
                  {
                      if((*it)->is_wire())
                        lgc = *it;

                      if((*it)->net->id_ != cur_net_num)
                      {
                          TRecti problem_rect;
                          if(is_vertical)
                          {
                              problem_rect = TRecti(cur_iter->first, Ys[q], cur_iter->first + 10, Ys[q + 1]);
                          }
                          else
                          {
                              problem_rect = TRecti(Xs[q], cur_iter->first, Xs[q + 1], cur_iter->first + 10);
                          }
                          std :: cerr << "[WARNING] Nets '" << (*it)->net->name_  << "' and '" <<
                                         df.get_net_name_by_id(cur_net_num) << "' seems to be shorted at rect "
                                      << problem_rect << std :: endl;
                      }
                  }
              }
          }
          else
          {
              if(is_cond)
              {
                  double _left = start_coord * mul;
                  double _right = (*sl_coord)[q] * mul;

                  drawn_conductor_piece2d dcp;
                  dcp.old_net_number = lgc->net->id_;
                  dcp.net_number = lgc->segment_num;
                  if(dcp.net_number <= 0)
                    dcp.net_number = segments_size + lgc->net->id_;
                  dcp.pos = 0.5 * (_left + _right);
                  dcp.width = _right - _left;
                  dcp.metal_num = layer_num;
                  dcp.segment_num = lgc->segment_num;

                  conductors.push_back(dcp);
                  pt_conductors.push_back(lgc);

                  is_cond = false;
                  lgc = 0;
              }
          }
        }
        // если проводник с краю
        if(is_cond)
        {
            double _left = start_coord * mul;
            double _right = (*sl_coord).back() * mul;

            drawn_conductor_piece2d dcp;
            dcp.net_number = lgc->segment_num;

            if(dcp.net_number <= 0)
              dcp.net_number = segments_size + lgc->net->id_;

            dcp.pos = 0.5 * (_left + _right);
            dcp.width = _right - _left;
            dcp.metal_num = layer_num;
            dcp.segment_num = lgc->segment_num;

            conductors.push_back(dcp);
            pt_conductors.push_back(lgc);
            is_cond = false;
            lgc = 0;
        }
        change_profile = false;
    }
}

bool layer_geometry ::
      fill_cond_from_segment(double X_beg, double X_end,
                             std :: vector<drawn_conductor_piece2d>& arr) const
{
  arr.clear();
  // Находим первый проводник у которого right() > X_beg.
  auto it = std::lower_bound(conductors.begin(), conductors.end(), X_beg,
      [](const drawn_conductor_piece2d& c, double x) { return c.right() <= x; });

  for (; it != conductors.end() && it->left() < X_end; ++it)
  {
    drawn_conductor_piece2d cur = *it;
    cur.cut_left(X_beg);
    cur.cut_right(X_end);
    arr.push_back(cur);
  }

  if(arr.size() == 1 && arr.front().left() <= X_beg && arr.front().right() >= X_end)
  {
    // plate
    return true;
  }
  // не plate
  return false;
}



bool DesignGeometry :: compute_NetRFS(const TNet * net)
{
  if (!net) {
    LOG_ERROR("failed to run compute_NetRFS, because net is nullptr");
    return false;
  }

  LOG_DEBUG_F("runnning compute_NetRFS with network - '%s'", net->name_.c_str());

  const auto & conn = net_pin_map.find(net);
  if(conn == net_pin_map.end())
  {
    std :: cerr << "No pin connection found for net " << net->name_ << std :: endl;
    return false;
  }

  opd.init(def, &segment2net, &segments);
  int rect_num = 1;
  int via_num = 1;
  std :: map<int, std :: vector<TPolygon> > polys_by_layer;
  std :: vector<via_pt>  vias_loc;
  for(size_t w = 0; w < net->wires_.size(); w++)
  {
      const TWire * twire = net->wires_[w];
      for(size_t ws = 0; ws < twire->wire_segments_.size(); ws++)
      {
          const TWireSegment * tws = twire->wire_segments_[ws];
          int lay_num = def->get_lef()->layers().indexOf(tws->layer_name_);
          const TLayer * lay = def->get_lef()->layers().get(lay_num);

          if(lay_num >= 0 && lay->type() == TLayer::Type::routing)
          {
              const TLayer * layer = def->get_lef()->layers().get(lay_num);
              int def_width = layer->width() * def->get_dbu();
              for(size_t q(0); q < tws->rpoints_.size(); q++)
              {
                  const TRoutingPoint * rp = tws->rpoints_[q];
                  TVec2i cur_pt(rp->x_, rp->y_);

                  if(rp->has_rect())
                  {
                      polys_by_layer[lay_num]
                          .push_back(TPolygon(*rp->rect, rect_num++));
                      //  DrawBox(p, *rp->rect, lay_num);
                  }

                  if(rp->has_via())
                  {
                      const TVia * via = rp->via;//def->get_via(rp->via_name);
                      if(via)
                      {
                         // DrawVia(p, *via, TVec2i(rp->x_, rp->y_));
                         // теперь прямоугольники в металлах
                          int lbot = -1;
                          int ltop = -1;
                          TRectf cut_rect;
                          for(const TVia::Layer& l : via->layers())
                          {
                             int ln = l.layer()->number();
                             const TLayer * layn = def->get_lef()->layers().get(ln);

                              if(layn->type() == TLayer::Type::routing)
                                {
                                  if(lbot >= 0 && lbot != ln )
                                  {
                                    ltop = ln;
                                  }
                                  else
                                    lbot = ln;

                                  for(const auto& r : l.rects())
                                  {
                                      TRecti trn(rp->x_ + r.left,
                                                 rp->y_ + r.bottom,
                                                 rp->x_ + r.right,
                                                 rp->y_ + r.top);



                                      {
                                          polys_by_layer[ln]
                                              .push_back(TPolygon(trn, rect_num++));

                                      }
                                  }
                                }
                              else
                                {
                                  cut_rect = l.rect();
                                }
                          }

                          if(lbot >= 0 && ltop >= 0)
                          {
                            if(lbot > ltop)
                              std :: swap(lbot, ltop);
                            int ln_bot = -1, ln_top = -1;
                            double res = 0;
                            const TLayer * layer_bot = def->get_lef()->layers().get(lbot);
                            if(layer_bot)
                            {
                              ln_bot = techHelper_.conductorLayerIndex(layer_bot->name());
                            }

                            const TLayer * layer_top = def->get_lef()->layers().get(ltop);
                            if(layer_top)
                            {
                              ln_top = techHelper_.conductorLayerIndex(layer_top->name());
                            }

                            auto * v = prc->get_via(ln_bot, ln_top);
                            if(v && v->get_resistance())
                              res = v->get_resistance()->value();
                            vias_loc.push_back(via_pt(TVec2i(rp->x_, rp->y_),
                                                      cut_rect, via_num++, via, res, lbot, ltop));
                          }
                      }
                    }

                  // добавляем трек
                  if(q) // q > 0
                  {
                      const TRoutingPoint * pre_rp = tws->rpoints_[q - 1];
                      int cur_width = tws->width_ ? tws->width_ : def_width;
                      int cur_ext = net->is_special_net() ? 0 : cur_width / 2;

                      //rect_layers[lay_num].add_wire(net_num, ,
                      //                                  cur_pt,
                      //                                  cur_width,
                      //                                  cur_ext);

                      TVec2i beg_pt = TVec2i(pre_rp->x_, pre_rp->y_);
                      TVec2i end_pt = cur_pt;
                      TNumberedRecti seg_rect;

                      double w = cur_width / 2;
                      if(beg_pt.x == end_pt.x)
                      {
                          // вертикальная трасса
                          int top = beg_pt.y;
                          int bottom = end_pt.y;
                          if(top < bottom)
                              std :: swap(top, bottom);

                          seg_rect = TRecti(beg_pt.x - w, bottom - cur_ext,
                                            beg_pt.x + w, top + cur_ext);
                      }
                      else if(beg_pt.y == end_pt.y)
                      {
                          // горизонтальная трасса
                          int left = beg_pt.x;
                          int right = end_pt.x;
                          if(left > right)
                              std :: swap(left, right);

                          seg_rect = TRecti(left - cur_ext, beg_pt.y - w,
                                            right + cur_ext, beg_pt.y + w);
                      }
                      else
                      {
                          // наклонная трасса
                          std :: cerr << "Пока не поддерживаем наколнную трассировку" << std :: endl;
                      }

                      seg_rect.Normalize();
                      polys_by_layer[lay_num]
                          .push_back(TPolygon(seg_rect, rect_num++));

                  }
              }

          }
          else
          {
              std :: cerr << "Layer '" << tws->layer_name_
                         << "' is not found." << std :: endl;
          }
      }

  }

  //for(size_t )
  int con_number = conn->second.size();
  std :: set<std :: pair<int, int> > shrts;

  std :: stringstream str;
  str << "net_" << net->name_ << ".rep";
  std :: ofstream ofs(str.str());

  size_t poly_num = 0;

  for(auto & pl : polys_by_layer)
  {
    std :: vector<TPolygon> res;
    polygon_flatten(pl.second, res, shrts);
#if 0
    std :: stringstream ds;
    ds << "src_poly_layer_" << pl.first << "_n_" << poly_num;
    std :: ofstream ofs_src(ds.str());

    for(auto ttp : pl.second)
    {
        ofs_src << ttp;
        ofs_src << std :: endl << std :: endl;
    }

    ofs_src.close();


    std :: stringstream ds2;
    ds2 << "dst_poly_layer_" << pl.first << "_n_" << poly_num;
    std :: ofstream ofs_dst(ds2.str());

    for(auto ttp : res)
    {
        ofs_dst << ttp;
        ofs_dst << std :: endl << std :: endl;
    }

    ofs_dst.close();
    poly_num++;

#endif

    int ln = pl.first;
    for(auto & p : res)
    {
      std :: vector<TVec2f> verts;
      std :: vector<Interface2d> ifaces;

      for(auto & t : p.verts)
      {
        verts.push_back(i2f(t));
      }

      for(size_t q(0); q < verts.size(); q++)
      {
        Interface2d i;
        i.beg_vertex = q;
        i.end_vertex = (q + 1) % verts.size();
        i.eps_left = 1;
        i.eps_right = 0;
        i.interface_dir = 1;
        i.net_num = -1;
        ifaces.push_back(i);
      }

      std :: vector<TPolygon> ports;

      // теперь заполняем виа и коннешны
      for(size_t n = 0; n < vias_loc.size(); n++)
      {
          const via_pt& v = vias_loc[n];
          if(v.has_layer(ln) && p.is_inside(v.get_via_rect().center()))
          {
            int net_number = con_number + n + 1;
            int vn = verts.size();
            ports.push_back(TPolygon(v.get_via_rect(), net_number));
          }
      }

      for(size_t cn = 0; cn < conn->second.size(); cn++)
      {
          LGPinConnection * pc = conn->second[cn];
          for(size_t cnum = 0; cnum < pc->get_num_cons(); cnum++)
          {
              TRecti r = pc->get_rect(cnum);
              int lay_num = pc->get_layer(cnum)->number();

              if(lay_num == ln && p.is_inside(r.center()))
              {
                  int net_number = cn + 1;
                  int vn = verts.size();
                  TRecti rr = decrease_rect(0.7, r);
                  ports.push_back(TPolygon(rr, net_number));
              }
          }
      }

      std :: vector<TPolygon> port_res;
      shrts.clear();
      polygon_flatten(ports, port_res, shrts);

      // Анализируем замыкания
      for(auto & sr : shrts)
      {
        if(sr.first <= con_number && sr.second <= con_number)
        {
          std :: cerr << "Net connections are intersected!" << std :: endl;
        }
        else
        if(sr.first <= con_number && sr.second > con_number)
        {
          // port2via
          via_pt& vp = vias_loc[sr.second - 1 - con_number];
          if(ln == vp.ltop)
            vp.connect_top = sr.first;
          else if(ln == vp.lbottom)
            vp.connect_bottom = sr.first;
        }
        else if(sr.first > con_number && sr.second > con_number)
        {
          via_pt& v1 = vias_loc[sr.first - 1 - con_number];
          via_pt& v2 = vias_loc[sr.second - 1 - con_number];

          if(v1.ltop == ln && v2.ltop == ln)
          {
            v2.connect_top = sr.first;
            v1.connect_top = sr.second;
          }
          else if(v1.lbottom == ln && v2.ltop == ln)
          {
            v2.connect_top = sr.first;
            v1.connect_bottom = sr.second;
          }
          else if(v1.lbottom == ln && v2.lbottom == ln)
          {
            v2.connect_bottom = sr.first;
            v1.connect_bottom = sr.second;
          }
          else if(v1.ltop == ln && v2.lbottom == ln)
          {
            v2.connect_bottom = sr.first;
            v1.connect_top = sr.second;
          }
        }
      }

      for(auto& pr : port_res)
      {
          size_t s  = verts.size();
          pr.flip();
          for(auto & t : pr.verts)
          {
            verts.push_back(i2f(t));
          }

          for(size_t q(s); q < verts.size(); q++)
          {
            Interface2d i;
            i.beg_vertex = q;
            if((q + 1) < verts.size())
                i.end_vertex = (q + 1);
            else
                i.end_vertex = s;
            i.eps_left = 1;
            i.eps_right = 0;
            i.interface_dir = 1;
            i.net_num = pr.net_number;
            ifaces.push_back(i);
          }
      }

      BemFieldSolver2d fs;
      std::map< std::pair<int,int>, double > Rnetl;
      // перевод в микроны
      for(auto& v : verts)
      {
        v.x /= def->get_dbu();
        v.y /= def->get_dbu();
      }

      fs.compR(verts, ifaces, Rnetl);

      const TLayer * dl = def->get_lef()->layers().get(ln);
      int ln_ict = techHelper_.conductorLayerIndex(dl->name());
      const conductor_layer * ict_layer = prc->get_conductor(ln_ict);
      const Resistance * res = ict_layer ? ict_layer->get_resistance() : nullptr;
      double rresist = 1.0;
      if(res)
      {
        Resistance :: ResParams rp;
        rp.spacing = ict_layer->get_min_spacing();
        rp.width = ict_layer->get_min_width();
        rp.thickness = ict_layer->get_thickness();
        rresist = res->value(&rp);
      }

      // обрабатываем результат
      for(auto & r : Rnetl)
      {
        int n1 = r.first.first;
        int n2 = r.first.second;
        std :: string s1, s2;
        if(n1 <= con_number)
        {
          LGPinConnection * lgpc = conn->second[n1 - 1];
          s1 = lgpc->get_info();
        }
        else
        {
          int vn = n1 - 1 - con_number;
          const via_pt& vpt(vias_loc[vn]);

          std :: stringstream str1;
          if(vpt.ltop == ln)
          {
            if(vpt.connect_top < 0 || vpt.connect_top - 1 > vn)
               str1 << "via_" << vn + 1 << "_top";
            else
            {
              if(vpt.connect_top <= con_number)
              {
                LGPinConnection * lgpc = conn->second[n1 - 1];
                str1 << lgpc->get_info();
              }
              else
              {
                str1 << "via_" << vpt.connect_top - 1 - con_number << "_top";
              }
            }
          }
          else
          {
            if(vpt.connect_bottom < 0 || vpt.connect_bottom - 1 > vn)
              str1 << "via_" << vn + 1 << "_bottom";
            else
            {
              if(vpt.connect_bottom <= con_number)
              {
                LGPinConnection * lgpc = conn->second[n1 - 1];
                str1 << lgpc->get_info();
              }
              else
              {
                str1 << "via_" << vpt.connect_bottom - 1 - con_number << "_bottom";
              }
            }
          }
          s1 = str1.str();
        }

        if(n2 <= con_number)
        {
          LGPinConnection * lgpc = conn->second[n2 - 1];
          s2 = lgpc->get_info();
        }
        else
        {
          int vn = n2 - 1 - con_number;
          const via_pt& vpt(vias_loc[vn]);
          std :: stringstream str2;
          if(vpt.ltop == ln)
          {
            if(vpt.connect_top < 0 || vpt.connect_top - 1 > vn)
               str2 << "via_" << vn + 1 << "_top";
            else
            {
              if(vpt.connect_top <= con_number)
              {
                LGPinConnection * lgpc = conn->second[n2 - 1];
                str2 << lgpc->get_info();
              }
              else
              {
                str2<< "via_" << vpt.connect_top - 1 - con_number << "_top";
              }
            }
          }
          else
          {
            if(vpt.connect_bottom < 0 || vpt.connect_bottom - 1 > vn)
              str2 << "via_" << vn + 1 << "_bottom";
            else
            {
              if(vpt.connect_bottom <= con_number)
              {
                LGPinConnection * lgpc = conn->second[n2 - 1];
                str2 << lgpc->get_info();
              }
              else
              {
                str2 << "via_" << vpt.connect_bottom - 1 - con_number << "_bottom";
              }
            }
          }
          s2 = str2.str();
        }

        ofs << "{" << s1 << "}:{" << s2 << "} " << rresist * r.second << std :: endl;
      }
    }

  }


  for(size_t t = 0; t < vias_loc.size(); t++)
  {
      const via_pt& v = vias_loc[t];
      std :: stringstream str1, str2;
      if(v.connect_top < 0 || v.connect_top - 1 > t)
      {
        str1 << "via_" << t + 1 << "_top";
      }
      else
      {
        if(v.connect_top <= con_number)
        {
            LGPinConnection * lgpc = conn->second[v.connect_top - 1];
            str1 << lgpc->get_info();
        }
        else
        {
          str1 << "via_" << v.connect_top << "_bottom";
        }
      }
      if(v.connect_bottom < 0 || v.connect_bottom - 1 > t)
      {
        str2 << "via_" << t + 1 << "_bottom";
      }
      else
      {
        if(v.connect_bottom <= con_number)
        {
              LGPinConnection * lgpc = conn->second[v.connect_bottom - 1];
              str2 << lgpc->get_info();
        }
        else
        {
          str2 << "via_" << v.connect_bottom << "_top";
        }
      }
        ofs << "{" << str1.str() << "}:{" << str2.str() << "} "
            << v.resistance << std :: endl;

  }

  ofs.close();
  return true;
}

bool DesignGeometry::compute_NetRFS(const std::string& netName) {
    if (const TNet* net = getNetByName(netName, net_pin_map)) {
        return compute_NetRFS(net);
    }
    LOG_ERROR_F("failed to find net - '%s' for running compute_NetRFS algo", netName.c_str());
    return false; 
}

bool DesignGeometry :: DoNetGeometry(const TNet * net)
{
    //std :: cerr << "Process net " << net->name_ << std :: endl;
    std :: vector<std :: vector<TNumberedRecti> > numbered_rects;
    numbered_rects.resize(def->get_lef()->layers().count());
    std :: vector<ObjectInfo> objects;
    std :: vector<WireConnect> wconnects;
    std :: vector<LGWire*> loc_wires;
    std :: vector<LGPinConnection*> net_pins;
    int connection_hash = 0;

    // делаем препроцессор проводов, короткие провода состыковываем в длинные - вертикальные или горизонтальные
    ////////////////////////////////////////////////////////////////////////////////////////////////////////////
    ///
    for(size_t w = 0; w < net->wires_.size(); w++)
    {
        const TWire * twire = net->wires_[w];
        for(size_t ws = 0; ws < twire->wire_segments_.size(); ws++)
        {
            const TWireSegment * tws = twire->wire_segments_[ws];
            int lay_num = def->get_lef()->layers().indexOf(tws->layer_name_);

            if(lay_num >= 0)
            {
                const TLayer * layer = def->get_lef()->layers().get(lay_num);
                int def_width = layer->width() * def->get_dbu();
                for(size_t q(0); q < tws->rpoints_.size(); q++)
                {
                    const TRoutingPoint * rp = tws->rpoints_[q];
                    TVec2i cur_pt(rp->x_, rp->y_);

                    if(rp->has_rect())
                    {
                        //  DrawBox(p, *rp->rect, lay_num);
                    }

                    // добавляем трек
                    if(q) // q > 0
                    {
                        const TRoutingPoint * pre_rp = tws->rpoints_[q - 1];
                        int cur_width = tws->width_ ? tws->width_ : def_width;
                        int cur_ext = net->is_special_net() ? 0 : cur_width / 2;

                        bool is_wire_vert = (pre_rp->x_ == rp->x_);

                        //rect_layers[lay_num].add_wire(net_num, ,
                        //                                  cur_pt,
                        //                                  cur_width,
                        //                                  cur_ext);

                        TVec2i beg_pt = TVec2i(pre_rp->x_, pre_rp->y_);
                        TVec2i end_pt = cur_pt;
                        TNumberedRecti seg_rect;

                        double w = cur_width / 2;
                        if(beg_pt.x == end_pt.x)
                        {
                            // вертикальная трасса
                            int top = beg_pt.y;
                            int bottom = end_pt.y;
                            if(top < bottom)
                                std :: swap(top, bottom);

                            seg_rect = TRecti(beg_pt.x - w, bottom - cur_ext,
                                              beg_pt.x + w, top + cur_ext);
                        }
                        else if(beg_pt.y == end_pt.y)
                        {
                            // горизонтальная трасса
                            int left = beg_pt.x;
                            int right = end_pt.x;
                            if(left > right)
                                std :: swap(left, right);

                            seg_rect = TRecti(left - cur_ext, beg_pt.y - w,
                                              right + cur_ext, beg_pt.y + w);

                        }
                        else
                        {
                            // наклонная трасса
                            std :: cerr << "Пока не поддерживаем наколнную трассировку" << std :: endl;
                        }

                        seg_rect.Normalize();
                        // добавить кусок металла
                        LGWire * wire = new LGWire;
                        wire->net = net;
                        wire->layer = layer;
                        wire->rect = seg_rect;
                        wire->isVert = is_wire_vert;

                        seg_rect.id_number = wconnects.size();
                        wconnects.push_back(WireConnect(wire));
                        numbered_rects[lay_num].push_back(seg_rect);
                    }
                }

            }
            else
            {
                std :: cerr << "Layer '" << tws->layer_name_
                           << "' is not found." << std :: endl;
            }
        }

    }
    ///////////////////////////

    // отрбатываем соединения
    for(int ln = 0; ln < numbered_rects.size(); ln++)
    {
        std :: vector<NRIntersection> ints;
        const TLayer * connection_layer = def->get_lef()->layers().get(ln);

        if(find_intersected_pairs(numbered_rects[ln], ints))
        {
            // обрабатываем пересечения, в массиве objects лежает только LGWire *
            for(auto & intr : ints)
            {
                WireConnect & wc1(wconnects[intr.id1]);
                WireConnect & wc2(wconnects[intr.id2]);

                TRecti r1 = wc1.wire->rect;
                TRecti r2 = wc2.wire->rect;
                TRecti res_rect;

                bool chk = false;
                // можно уместить одним if-ом при условии прочтения слева направо,
                // но компилятор может не так разверуть, важно - вычисляемое значение res_rect

                if(check_coliner_horizontal(r1, r2, res_rect))
                {
                    chk = true;
                }
                else if(check_coliner_vertical(r1, r2, res_rect))
                {
                    chk = true;
                }

                if(chk)
                {
                   // delete obj2.wire;
                    MergeWireConnect(wconnects, intr.id1, intr.id2, res_rect);
                }
            }
        }
        numbered_rects[ln].clear();
    }

    // засовываем в loc_wires;
    for(int i = 0; i < wconnects.size(); i++)
    {
        WireConnect & wci(wconnects[i]);
        if(wci.id_connected_to < 0)
        {
            LGWire * w = wci.wire;
            loc_wires.push_back(w);
            numbered_rects[w->layer->number()].push_back(TNumberedRecti(w->rect, objects.size()));
            objects.push_back(w);
        }
    }



    for(size_t w = 0; w < net->wires_.size(); w++)
    {
        const TWire * twire = net->wires_[w];
        for(size_t ws = 0; ws < twire->wire_segments_.size(); ws++)
        {
            const TWireSegment * tws = twire->wire_segments_[ws];
            int lay_num = def->get_lef()->layers().indexOf(tws->layer_name_);

            if(lay_num >= 0)
            {
                const TLayer * layer = def->get_lef()->layers().get(lay_num);
                int def_width = layer->width() * def->get_dbu();
                for(size_t q(0); q < tws->rpoints_.size(); q++)
                {
                    const TRoutingPoint * rp = tws->rpoints_[q];
                    TVec2i cur_pt(rp->x_, rp->y_);
                    // добавляем via
                    if(rp->has_via())
                    {
                        const TVia * tvia = rp->via;//def->get_via(rp->via_name);
                        if(tvia)
                        {
                           // DrawVia(p, *via, TVec2i(rp->x_, rp->y_));
                            LGVia * v = new LGVia;
                            design_vias.push_back(v);
                            v->net = net;
                            v->via = tvia;
                            v->pt = TVec2i(rp->x_, rp->y_);
                            int rn = objects.size();
                            objects.push_back(ObjectInfo(v));

                            // теперь прямоугольники в металлах
                            for(const TVia::Layer& l : tvia->layers())
                            {
                                int ln = l.layer()->number();
                                for(const auto& r : l.rects())
                                {
                                    TNumberedRecti trn(rp->x_ + r.left,
                                                       rp->y_ + r.bottom,
                                                       rp->x_ + r.right,
                                                       rp->y_ + r.top, rn);
                                    numbered_rects[ln].push_back(trn);
                                    int lay_num = techHelper_.conductorLayerIndex(l.layer()->name());
                                    if(lay_num != -1)
                                    {
                                        addConductorWithCoord(TRecti_cond(rp->x_ + r.left,
                                                              rp->y_ + r.bottom,
                                                              rp->x_ + r.right,
                                                              rp->y_ + r.top, v),
                                                              lay_num);
                                    }
                                }
                            }
                        }
                    }


                    //if(rp)


                    if(rp->has_rect())
                    {
                      //  DrawBox(p, *rp->rect, lay_num);
                    }

                }

            }
            else
            {
                std :: cerr << "Layer '" << tws->layer_name_
                           << "' is not found." << std :: endl;
            }
        }

    }



    for(auto & c : net->connections_)
    {
        if( c->component_ && (c->component_->is_fixed_ || c->component_->is_placed_))
        {
            const TComponent& comp(*c->component_);
            TRecti scene_comp_rect = comp.get_comp_rect_i(def->get_dbu());

            TRecti pin_bb;
            bool first = true;

            TVec2f eX, eY, dO;
            comp.get_basis_origin(eX, eY, dO);
            //auto pin_map = comp.lef_macro_->pin_umap_;
            int rn = objects.size();
            LGPinConnection * pin_con = new LGPinConnection(c);
            connections.push_back(pin_con);
            pin_con_by_defcon[c] = pin_con;
            net_pins.push_back(pin_con);
            objects.push_back(pin_con);

            for (size_t i = 0; i < c->int_pin_->countPorts(); ++i)
            {
                const TPort* prt = c->int_pin_->portByIndex(i);

                for (size_t j = 0; j < prt->countGeom(); ++j)
                {
                    int ln = prt->geomByIndex(j)->layer()->number();
                    TRecti bb = get_comp_geometry_rect(eX, eY, dO, def->get_dbu(),
                                                       comp.x_, comp.y_, prt->boundinBox());
                    for(size_t k = 0; k < prt->geomByIndex(j)->countRects(); ++k)
                    {
                        const TRectf* pb = prt->geomByIndex(j)->rectByIndex(k);
                        TRecti rr = get_comp_geometry_rect(eX, eY, dO, def->get_dbu(),
                                                                    comp.x_, comp.y_, *pb);
                        TNumberedRecti trn(rr, rn );
                        numbered_rects[ln].push_back(trn);

                        // ================================================================
                        // ПРОВОД ПИНА только для СВЯЗНОСТИ
                        // ================================================================
                        // Геометрия пина создает LGWire для обеспечения обнаружения связности
                        // между обычными проводами и пинами через find_intersected_pairs().
                        //
                        // КРИТИЧНО: Провода пинов используют ConductorPurpose::CONNECTIVITY_ONLY
                        // для участия ТОЛЬКО в связности (objects[], numbered_rects[]),
                        // но НЕ в field solver (m_layer_geometry[]).
                        //
                        // Почему CONNECTIVITY_ONLY:
                        // - Геометрия провода пина перекрывается с реальным соединением пина
                        // - Включение в field solver создает дублирующие/некорректные индексы BEM
                        // - Некорректные индексы (напр. 1070902250) приводят к краху SPEF/DSPF writer:
                        //   "vector::_M_range_check: __n >= this->size()"
                        //
                        // См: документацию enum ConductorPurpose для деталей
                        
                        int lay_num = techHelper_.conductorLayerIndex(ln);
                        if(lay_num != -1)
                        {
                            bool is_wire_vert = rr.right - rr.left < rr.top - rr.bottom;

                            auto wire = std::make_shared<LGWire>();
                            wire->net = net;
                            wire->layer = prt->geomByIndex(j)->layer();
                            wire->rect = rr;
                            wire->isVert = is_wire_vert;

                            // Добавляем провод пина ТОЛЬКО для связности (не для field solver)
                            addConductorWithCoord(TRecti_cond(rr, wire.get()), lay_num, ConductorPurpose::CONNECTIVITY_ONLY);
                            pin_con->pin_wires.push_back(wire);
                        }

                        if(first)
                        {
                            first = false;
                            pin_bb = rr;
                        }
                        else
                        {
                            pin_bb.Enlarge(rr);
                        }
                    }
                }

            }

        }
        else
        {
            // Внешний пин
            if(c->ext_pin_)
            {
                LGPinConnection * pin_con = nullptr;
                int rn = -1;

                TRecti pin_bb;
                bool first = true;

                for(const auto& pp : c->ext_pin_->ext_ports_)
                {
                    if(pp.is_placed_ || pp.is_fixed_)
                    {
                        if(!pin_con)
                        {
                            rn = objects.size();
                            pin_con = new LGPinConnection(c);
                            connections.push_back(pin_con);
                            net_pins.push_back(pin_con);
                            objects.push_back(pin_con);
                            pin_con_by_defcon[c] = pin_con;
                        }

                        TVec2i eX, eY;
                        pp.get_basis_origin_i(eX, eY);
                        for(const auto& lg : pp.layer_geometry)
                        {
                            int ln = lg.layer_->number();
                            if(lg.polygon_.verts.empty())
                            {
                                // прямоугольник
                                TVec2i ll = pp.pt + lg.rect_.left * eX + lg.rect_.bottom * eY;
                                TVec2i ur = pp.pt + lg.rect_.right * eX + lg.rect_.top * eY;
                                TRecti grect(ll, ur);

                                TNumberedRecti trn(grect, rn );
                                numbered_rects[ln].push_back(trn);

                                if(first)
                                {
                                    first = false;
                                    pin_bb = grect;
                                }
                                else
                                {
                                    pin_bb.Enlarge(grect);
                                }
                            }
                            else
                            {
                                // НЕ прямоугольник
                                std :: cerr << "Not rectangle is not supported yet" << std :: endl;
                            }

                        }

                        for(const auto& v : pp.port_vias)
                        {
                            const TVia * via = v.via;//def->get_via(rp->via_name);
                            if(via)
                            {
                                // DrawVia(p, *via, TVec2i(rp->x_, rp->y_));
                                LGVia * vv = new LGVia;
                                design_vias.push_back(vv);
                                vv->net = net;
                                vv->via = via;
                                vv->pt = v.pt + pp.pt;

                                int rn = objects.size();
                                objects.push_back(ObjectInfo(vv));

                                // теперь прямоугольники в металлах
                                for(const TVia::Layer& l : via->layers())
                                {
                                    int ln = l.layer()->number();
                                    for(const auto& r : l.rects())
                                    {
                                        TRecti vrect(v.pt.x + r.left,
                                                     v.pt.y + r.bottom,
                                                     v.pt.x + r.right,
                                                     v.pt.y + r.top);
                                        TNumberedRecti trn(vrect, rn);
                                        numbered_rects[ln].push_back(trn);

                                        if(first)
                                        {
                                            first = false;
                                            pin_bb = vrect;
                                        }
                                        else
                                        {
                                            pin_bb.Enlarge(vrect);
                                        }

                                        int lay_num = techHelper_.conductorLayerIndex(l.layer()->number());
                                        if(lay_num != -1)
                                        {
                                            addConductorWithCoord(TRecti_cond(
                                                                  vv->pt.x + r.left,
                                                                  vv->pt.y + r.bottom,
                                                                  vv->pt.x + r.right,
                                                                  vv->pt.y + r.top, vv),
                                                                  lay_num);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                if(pin_con)
                {
                  pin_con->x_ = pin_bb.left;
                  pin_con->y_ = pin_bb.bottom;
                }
            }
        }
    }

    // отрбатываем соединения
    for(int ln = 0; ln < numbered_rects.size(); ln++)
    {
        std :: vector<NRIntersection> ints;
        const TLayer * connection_layer = def->get_lef()->layers().get(ln);
        //std :: set<LGVia*> touched_vias;
        if(find_intersected_pairs(numbered_rects[ln], ints))
        {
          // нужно отсечь ситуацию, когда проводники пересекаются между собой
          // и оба проводника пересекаются с VIA
          // в этом случае одно пересечение с VIA надо отсеч
            std :: map<LGVia *, std :: vector<NRIntersection>, LGViaPtrComparator> via_con;


          // обрабатываем пересечения
            for(auto & intr : ints)
            {
              ObjectInfo & obj1(objects[intr.id1]);
              ObjectInfo & obj2(objects[intr.id2]);

              //std :: cerr << "ID1 = " << intr.id1 << " ID2 = " << intr.id2 << std :: endl;

              if(obj1.type == WIRE && obj2.type == WIRE)
              {
                connect_wire2wire(obj1.wire, obj2.wire, intr.intersected_part, connection_layer, connection_hash);
              }
              else if(obj1.type == WIRE && obj2.type == VIA)
              {
                  via_con[obj2.via].push_back(intr);
              }
              else if(obj1.type == VIA && obj2.type == WIRE)
              {
                  NRIntersection r2 = intr;
                  std :: swap(r2.id1, r2.id2);
                  via_con[obj1.via].push_back( r2);
              }
              else if(obj1.type == VIA && obj2.type == VIA)
              {
                    // вставить анализ того, что вии стоят одна над другой и не
                    // пересекаются краями, а между ними есть перемычка

                    connect_via2via(obj1.via, obj2.via,
                                    intr.intersected_part, connection_layer, connection_hash);
              }
              else if(obj1.type == WIRE && obj2.type == PIN)
              {
                  connect_wire2connection(obj1.wire, obj2.pin_connecton,
                                          intr.intersected_part, connection_layer, connection_hash);
              }
              else if(obj1.type == PIN && obj2.type == WIRE)
              {
                  connect_wire2connection(obj2.wire, obj1.pin_connecton,
                                          intr.intersected_part, connection_layer, connection_hash);
              }
              else if(obj1.type == VIA && obj2.type == PIN)
              {
                  connect_via2connection(obj1.via, obj2.pin_connecton,
                                         intr.intersected_part, connection_layer, connection_hash);
              }
              else if(obj1.type == PIN && obj2.type == VIA)
              {
                  connect_via2connection(obj2.via, obj1.pin_connecton,
                                         intr.intersected_part, connection_layer, connection_hash);
              }

              connection_hash++;
            }

            for(auto m : via_con)
            {
#if 0
                if(m.second.size() == 1)
                {
                    auto & ins = m.second.front();
                    ObjectInfo & obj1(objects[ins.id1]);
                    ObjectInfo & obj2(objects[ins.id2]);
                    connect_wire2via(obj1.wire, obj2.via,
                                     ins.intersected_part,
                                     connection_hash);
                }
                else
                {
                    auto & arr = m.second;
                    std :: stable_sort(arr.begin(), arr.end(), std :: greater<NRIntersection>());

                    for(size_t q(0); q < arr.size(); q++)
                    {
                        auto & cur_ins(arr[q]);
                        ObjectInfo & obj1(objects[cur_ins.id1]);
                        ObjectInfo & obj2(objects[cur_ins.id2]);
                        bool add = true;
                        if(q)
                        {
                            for(size_t r(0); r < q; r++)
                            {
                               auto & t_ins(arr[r]);
                               ObjectInfo & tobj(objects[t_ins.id1]);
                               if(obj1.wire->rect.IsInterscect(tobj.wire->rect))
                               {
                                   add = false;
                                   break;
                               }
                            }
                        }

                        if(add)
                        {
                            connect_wire2via(obj1.wire, obj2.via,
                                             cur_ins.intersected_part,
                                             connection_hash);
                        }
                    }
                }
#else
                for(size_t q(0); q < m.second.size(); q++)
                {
                    auto & cur_ins(m.second[q]);
                    ObjectInfo & obj1(objects[cur_ins.id1]);
                    ObjectInfo & obj2(objects[cur_ins.id2]);
                    connect_wire2via(obj1.wire, obj2.via,
                                 cur_ins.intersected_part,
                                 connection_layer,
                                 connection_hash);
#endif
                    connection_hash++;
                }
            }
        }

    }

    int pin_num = 1;

# if 1
    // убираем соединения между виами, если есть перемычка,
    // если есть wire, к которому присоединены обе via
    for(size_t o_num(0); o_num < objects.size(); o_num++)
    {
        ObjectInfo& o(objects[o_num]);
        if(o.type == VIA)
        {
            // анализ соединений, убираем кросс-соединения
            LGConductor * v = o.via;

            if(v->connections.size() > 2)
            {
                std :: map<LGConductor *, int, LGConductorPtrComparator> probe_cons;
                std :: map<LGPinConnection * , int> prob_pins;
                for(int i = 0; i < v->connections.size(); i++)
                {
                    auto& cc(v->connections[i]);
                    if(cc.type == LGCON_VIA)
                    {
                        probe_cons[cc.via] = i;
                    }
                    else if(cc.type == LGCON_WIRE)
                    {
                        probe_cons[cc.wire] = i;
                    }
                    else if(cc.is_real_port())
                    {
                        prob_pins[cc.port_connection] = i;
                    }
                }

                std :: set<int> connections_num2remove;
                for(auto& pm : prob_pins)
                {
                    LGPinConnection * ow = pm.first;
                    LGConnection& ow_con(v->connections[pm.second]);
                    for(size_t cn(0); cn < v->connections.size(); cn++)
                    {
                        if(cn != pm.second)
                        {
                            LGConnection& cc(v->connections[cn]);
                            if(cc.is_wire())
                            {
                                LGWire * w(cc.wire);
                                for(auto& ac : w->connections)
                                {
                                    if(ac.is_real_port() &&
                                        ac.port_connection->connection == ow->connection)
                                    {
                                        connections_num2remove.insert(pm.second);
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }

                for(auto& cm : probe_cons)
                {
                    LGConductor * ow = cm.first;
                    LGConnection& ow_con(v->connections[cm.second]);

                    if(ow->is_via() &&  (ow->get_rect().center() !=
                                         o.via->get_rect().center()))
                    {
                        for(int i = 0; i < ow->connections.size(); i++)
                        {
                            auto& cc(ow->connections[i]);
                            if(ow_con.connection_hash != cc.connection_hash &&
                                (cc.type == LGCON_WIRE))
                            {
                                auto  p = probe_cons.find(cc.get_conductor());
                                if(p != probe_cons.end())
                                {
                                    //?if(ow_con.con_rect.area() < cc.con_rect.area())
                                    {
                                      // удаляем ow_con
                                      connections_num2remove.insert(cm.second);
                                      break;
                                    }


                                }
                            }
                        }
                    }
                    else
                    if(ow->is_wire())
                    {
                        for(int i = 0; i < ow->connections.size(); i++)
                        {
                            auto& cc(ow->connections[i]);
                            if(ow_con.connection_hash != cc.connection_hash &&
                                (cc.type == LGCON_WIRE))
                            {
                                auto  p = probe_cons.find(cc.get_conductor());
                                if(p != probe_cons.end())
                                {
                                    if(ow_con.con_rect.area() < cc.con_rect.area())
                                    {
                                        // удаляем ow_con
                                        connections_num2remove.insert(cm.second);
                                        break;
                                    }


                                }
                            }
                        }
                    }
                }
                // УДАЛЯЕМ ПОМЕЧЕННЫЕ СОЕДИНЕНИЯ
                disconnect_wire2conductor(v, connections_num2remove);
            }

        }
    }
#endif


    for(auto & pc : net_pins)
    {
        if(pc->cons.size() > 1)
        {
            std :: map<LGConductor *, int, LGConductorPtrComparator> probe_cons;
            for(size_t q(0); q < pc->cons.size(); q++)
            {
                LGConnection & cc(pc->cons[q]);
                {
                    if(cc.type == LGCON_WIRE)
                    {
                        probe_cons[cc.wire] = q;
                    }
                    else if(cc.type == LGCON_VIA)
                    {
                        probe_cons[cc.via] = q;
                    }
                }


                for(auto& cm : probe_cons)
                {
                    LGConductor * ow = cm.first;
                    std :: set<int> connections_num2remove;
                    for(int i = 0; i < ow->connections.size(); i++)
                    {
                        auto& cc2(ow->connections[i]);
                        if(probe_cons.find(cc2.get_conductor()) != probe_cons.end())
                        {
                          connections_num2remove.insert(i);
                        }
                    }
                    disconnect_wire2conductor(ow, connections_num2remove);
                }

            }

        }
    }

#if 1

    // Анализируем VIA и вставляем виртуальные пины
    for(auto & v : design_vias)
    {
        if(v->connections.size() > 2)
        {

            std :: map<const TLayer *, std :: vector<LGConnection> > cons;
            //std :: map<const TLayer *, std :: set<LGConductor*> > conds_set;
            for(size_t q(0); q < v->connections.size(); q++)
            {
                LGConnection & c(v->connections[q]);
                cons[c.layer].push_back(c);
              //  conds_set[c.layer].insert(c.get_conductor());
            }

            if(cons.size() != 2)
            {
                std :: cerr << "via has connections on "  << cons.size() << " layers!" << std :: endl;
                continue;
            }

            v->connections.clear();

            for(auto & it : cons)
            {
                if(it.second.size() > 1)
                {
                    TRectf con_rect;
                    bool found_layer = false;
                    for(const TVia::Layer& ll : v->via->layers())
                    {
                        if(ll.layer() == it.first)
                        {
                            con_rect = ll.rect();
                            found_layer = true;
                            break;
                        }
                    }
                    if(!found_layer)
                    {
                        std :: cerr << "Layer "  << it.first->name() << " was not found in via layers!" << std :: endl;
                        continue;
                    }

                    // проверяем, что VIA подключена к металлу на одном слое

                    // Создаем виртуальный пин и примыкаем все к нему, между проводниками связи убираем
                    LGVirtualPin * vpin = new LGVirtualPin();
                    vpin->layer = it.first;
                    vpin->net = v->net;
                    vpin->rect = TRecti(v->pt.x + con_rect.left,
                                        v->pt.y + con_rect.bottom,
                                        v->pt.x + con_rect.right,
                                        v->pt.y + con_rect.top);

                    std :: stringstream str_vpin;
                    str_vpin << net->name_ << "#" << pin_num++;
                    vpin->name = str_vpin.str();
                    virtual_pins.push_back(vpin);

                    for(size_t q(0); q <it.second.size(); q++)
                    {
                        auto & cc(it.second[q]);
                        disconnect_from_wire(cc);
                        for(size_t s(q + 1); s < it.second.size(); s++)
                        {
                            disconnect_connection2connection(cc, it.second[s]);
                        }
                    }

                    LGPinConnection * lgpc = new LGPinConnection(vpin);
                    connections.push_back(lgpc);
                    //net_pins.push_back(lgpc);

                    connect_via2connection(v, lgpc, vpin->rect, vpin->layer, connection_hash++);
                    //std :: set<LGConductor*> & cur_conds_set(conds_set[it.first]);

                    for(auto & cc : it.second)
                        connect_port(lgpc, cc, connection_hash++);
                }
                else
                    if(!it.second.empty())
                        v->connections.push_back(it.second.front());
            }
        }
    }
#endif

    // анализируем WIRE и где надо вставляем виртуальные пины
    //for(auto & o : objects)
    for(size_t o_num(0); o_num < objects.size(); o_num++)
    {
        ObjectInfo& o(objects[o_num]);
        if(o.type == UNKNOWN)
        {
            std :: cerr << "Warning: Found 'UNKNOWN' type of object! Net "
                       << net->name_ << "is analyzed." << std :: endl;
        }
        else if(o.type == WIRE)
        {
            // обрабатываем WIRE
            LGWire * w = o.wire;
            std :: stable_sort(w->connections.begin(), w->connections.end());
#if 1
            // анализ соединений, убираем кросс-соединения-циклы
            std :: map<LGConductor *, int, LGConductorPtrComparator> probe_cons;
            for(int i = 0; i < w->connections.size(); i++)
            {
                auto& cc(w->connections[i]);
                if(cc.type == LGCON_WIRE)
                {
                    probe_cons[cc.wire] = i;
                }
                else if(cc.type == LGCON_VIA)
                {
                    probe_cons[cc.via] = i;
                }
            }

            std :: set<int> connections_num2remove;
            for(auto& cm : probe_cons)
            {
                LGConductor * ow = cm.first;
                LGConnection& ow_con(w->connections[cm.second]);

                for(int i = 0; i < ow->connections.size(); i++)
                {
                    auto& cc(ow->connections[i]);
                    if(ow_con.connection_hash != cc.connection_hash &&
                        (cc.type == LGCON_WIRE || cc.type == LGCON_VIA))
                    {
                        auto  p = probe_cons.find(cc.get_conductor());
                        if(p != probe_cons.end())
                        {
                            // найдена проблема
                            if(ow_con.con_rect.area() < cc.con_rect.area())
                            {
                                // удаляем ow_con
                                connections_num2remove.insert(cm.second);
                                break;
                            }

                        }
                    }
                }
            }

            // УДАЛЯЕМ ПОМЕЧЕННЫЕ СОЕДИНЕНИЯ
            disconnect_wire2conductor(w, connections_num2remove); //!!! вернуть!!!
#endif
            if(w->connections.size() < 2)
            {
                std :: cerr << "[WARNING] Wire \"" << w->net->name_ << "\" has "  << w->connections.size()
                           <<  " connection." << std :: endl;
            }
            else if(w->connections.size() == 2)
            {

            }
            else if(w->connections.size() > 2)
            {
                // Выделим случай, когда > проводников сходятся в одной точке
                // -- сразу поставим виртуальный пин
#if 1
                int coord = -1;
                for(int q(0); q < w->connections.size(); q++)
                {
                    LGConnection & con(w->connections[q]);
                    if(con.coord == coord)
                    {
                        // нашли два одинаковых
                        int start_c = std :: min(q - 1, 0);
                        int end_c = q;
                        for(int l = q + 1; l < w->connections.size(); l++)
                        {
                            if(con.coord == coord)
                            {
                                end_c = l;
                            }
                            else
                            {
                                break;
                            }
                        }
                        q = end_c;

                        bool all_wires = true;
                        for(int l = start_c; l < end_c; l++)
                        {
                            LGConnection & con(w->connections[l]);
                            if(!con.is_wire())
                            {
                                all_wires = false;
                                break;
                            }
                        }

                        if(all_wires)
                        {

                            // вставляем виртуальный пин и все коннектим туда;
                            TRecti r = w->connections[start_c].con_rect;
                            for(int l = start_c; l < end_c; l++)
                            {
                                LGConnection & con(w->connections[l]);
                                r.Enlarge(con.con_rect);
                                disconnect_from_wire(con);
                                for(size_t s(l + 1); s < end_c; s++)
                                {
                                    disconnect_connection2connection(con, w->connections[l]);
                                }
                            }

                            // Создаем виртуальный пин и примыкаем все к нему, между проводниками связи убираем
                            LGVirtualPin * vpin = new LGVirtualPin();
                            vpin->layer = w->layer;
                            vpin->net = net;
                            vpin->rect = r;

                            std :: stringstream str_vpin;
                            str_vpin << net->name_ << "#" << pin_num++;
                            vpin->name = str_vpin.str();
                            virtual_pins.push_back(vpin);

                            LGPinConnection * lgpc = new LGPinConnection(vpin);
                            connections.push_back(lgpc);
                            //net_pins.push_back(lgpc);

                            std :: vector<LGConnection> t_cons;
                            for(int m(0); m < w->connections.size(); m++)
                            {
                                if(m >= start_c && m < end_c)
                                {

                                }
                                else
                                    t_cons.push_back(w->connections[m]);
                            }


                            for(int ll = start_c; ll < end_c; ll++)
                            {
                                LGConnection & con(w->connections[ll]);
                                connect_conductor2connection(con.get_conductor(), lgpc, con.con_rect, con.layer, connection_hash++);
                            }

                            w->connections.swap(t_cons);
                            connect_wire2connection(w, lgpc, r, w->layer, connection_hash++);
                            std :: stable_sort(w->connections.begin(), w->connections.end());
                            q = -1;
                        }
                    }
                    else
                        coord = con.coord;
                }
#endif
#if 1
                // если не средние присоединия - не порты - добавляем виртуальные пины
                for(size_t q(1); q < w->connections.size() - 1; q++)
                {
                    LGConnection & con(w->connections[q]);
                    if(con.type == LGCON_WIRE || con.type == LGCON_VIA)
                    {
                        LGVirtualPin * virt_pin = new LGVirtualPin;
                        virt_pin->rect = con.con_rect;
                        virt_pin->layer = w->layer;
                        virt_pin->net = net;
                        std :: stringstream str;
                        str << net->name_ << "#" << pin_num;
                        pin_num++;
                        virt_pin->name = str.str();
                        virtual_pins.push_back(virt_pin);

                        // надо виртуальный пин сконнектить с элементами
                        LGConductor * c2 = con.get_conductor();
                        // найдем там соединение с текущим проводником
                        bool other_con_found = false;
                        for(size_t cq(0); cq < c2->connections.size(); cq++)
                        {
                            LGConnection & con2(c2->connections[cq]);
                            if(con.connection_hash == con2.connection_hash)
                            {
                                LGPinConnection * lgpin = new LGPinConnection(virt_pin);
                                connections.push_back(lgpin);
                                //net_pins.push_back(lgpin);

                                con2.connection_hash = connection_hash;
                                connection_hash++;
                                con2.type = LGCON_VIRTPIN;
                                con2.port_connection = lgpin;
                                other_con_found = true;
                                // добавить connection со стороны пина
                                LGConnection pin_con1;

                                pin_con1.type = con.type;
                                pin_con1.con_rect = con.con_rect;
                                pin_con1.connection_hash = con2.connection_hash;
                                if(con.type == LGCON_WIRE)
                                {
                                    pin_con1.wire = con.wire;
                                }
                                else if(con.type == LGCON_VIA)
                                {
                                    pin_con1.via = con.via;
                                }
                                lgpin->cons.push_back(pin_con1);

                                con.type = LGCON_VIRTPIN;
                                con.port_connection = lgpin;

                                LGConnection pin_con2;

                                pin_con2.type = LGCON_WIRE;
                                pin_con2.con_rect = con.con_rect;
                                pin_con2.connection_hash = con.connection_hash;
                                pin_con2.wire = w;
                                lgpin->cons.push_back(pin_con2);
                                break;
                            }
                        }

                        if(!other_con_found)
                        {
                            std :: cerr << "[WARNING] Other connection for VIRT_PIN: '" << virt_pin->name
                                        << "' was not found" << std :: endl;
                        }

                        //con.type =
                    }
                }
#endif
            }
        }
    }


    int num2split = 0;
    std :: vector<LGWire*> new_loc_wires;
    for(size_t w_num(0); w_num < loc_wires.size(); w_num++)
    {

        // обрабатываем WIRE
        LGWire * w = loc_wires[w_num];
        std :: stable_sort(w->connections.begin(), w->connections.end());
        if(w->connections.size() > 2)
        {
            //num2split++;
            int new_wires = 0;
            for(int q = 0; q < w->connections.size() - 1; q++)
            {
                LGConnection& cb(w->connections[q]);
                LGConnection& ce(w->connections[q + 1]);
               // if(cb.is_virtual_pin())
                {
                    LGWire * wn = new LGWire;
                    new_loc_wires.push_back(wn);
                    new_wires++;
                    wn->layer = w->layer;
                    wn->net = w->net;
                    wn->isVert = w->isVert;
                    wn->rect = w->rect; /// вычисляем прямоугольник
                    TVec2i lvect(ce.con_rect.center() - cb.con_rect.center());
                    TRecti r(cb.con_rect);
                    r.Enlarge(ce.con_rect);
                    r.Normalize();

                    if(abs(lvect.x) > abs(lvect.y))
                    {
                        // горизонтальный
                        wn->rect.left= r.left;
                        wn->rect.right = r.right;
                    }
                    else
                    {
                        // вертикальный
                        wn->rect.bottom= r.bottom;
                        wn->rect.top = r.top;
                    }

                    connect_wire(wn, cb, connection_hash++);
                    connect_wire(wn, ce, connection_hash++);

                    int lay_num = techHelper_.conductorLayerIndex(wn->layer->number());
                    if(lay_num != -1)
                    {
                        addConductorWithCoord(TRecti_cond(wn->rect, wn), lay_num);
                    }
                }
            }
            if(new_wires)
            {
                // удаляем "длинный" провод
                for(auto & c : w->connections)
                    disconnect_from_wire(c);
                //  delete w;
                //w->connections.clear();
                delete w;
            }
            else
            {
                new_loc_wires.push_back(w);
                int lay_num = techHelper_.conductorLayerIndex(w->layer->number());
                if(lay_num != -1)
                {
                    addConductorWithCoord(TRecti_cond(w->rect, w), lay_num);
                }
            }
        }
        else
        {
            new_loc_wires.push_back(w);
            int lay_num = techHelper_.conductorLayerIndex(w->layer->number());
            if(lay_num != -1)
            {
                addConductorWithCoord(TRecti_cond(w->rect, w), lay_num);
            }
        }

    }

    design_wires.insert(design_wires.end(), new_loc_wires.begin(), new_loc_wires.end());
    net_pin_map[net] = net_pins;

    return true;
}

DesignGeometry :: ~DesignGeometry()
{
    clear();
}

void DesignGeometry :: clear()
{
    for(auto & p : design_vias)
        delete p;

    design_vias.clear();

    for(auto & p : design_wires)
        delete p;
    design_wires.clear();

    for(auto & p : virtual_pins)
        delete p;
    virtual_pins.clear();

    for(auto & p : connections)
        delete p;
    connections.clear();
    segment_map.clear();
}

#if 0  // COMMENTED OUT: Debug function, not used
bool DesignGeometry :: get_net_connections(TNet * net) // this function is just for debug
{
    if(!net)
    {
        std::cerr << "Warning: no net selected. Please select net." << std::endl;
        return false;
    }
    std::cout << "----- wires.size=" << get_design_wires().size() << "-----" << std::endl;
    int i = 0;
    for(auto & c : get_design_wires())
    {
        LGWire * w = c;
        //printf("pvr w=%p name='%s' '%s'\n", w, w->net->name_.c_str(), net->name_.c_str()); fflush(stdout);
        //printf("pvr w=%p net=%p %p\n", w, w->net, net); fflush(stdout);
        if(w && w->net->name_ == net->name_)
        {
            std :: stringstream str;
            str << c;
            LGConnection con = c->connections[0];
            TRecti r = w->get_rect();
            std::cout << i << " " << str.str() << " " << w->net->name_ << " (wire) seg.num.=" << w->segment_num << " rect=" << r
                      << " connections.size=" << w->connections.size() << std::endl;
            for(auto & cn : c->connections)
                std::cout << "    con.hash=" << cn.connection_hash << std::endl;
        }
        ++i;
    }
    i = 0;
    std::cout << "----- vias.size=" << get_design_vias().size() << "-----" << std::endl;
    for(auto & c : get_design_vias())
    {
        LGVia * v = c;
        if(v && v->net->name_ == net->name_)
        {
            std :: stringstream str;
            str << c;
            TRecti r = v->get_rect();
            std::cout << i << " " << str.str() << " " << v->net->name_  << " (via) seg.num.=" << v->segment_num << " rect=" << r
                      << " connections.size=" << v->connections.size() << std::endl;
            for(auto & cn : c->connections)
                std::cout << "    con.hash=" << cn.connection_hash << std::endl;
        }
        ++i;
    }
    return true;
}
#endif  // COMMENTED OUT: Debug function, not used

#if 0  // COMMENTED OUT: Used only in scanAll_old
void DesignGeometry :: setIsVertical()
{
    for(auto & c : get_design_wires())
    {
        LGWire* w = c;
        if(w->connections.size() == 2)
        {
            w->isVert = isConductorVertical(w->connections[0].con_rect, w->connections[1].con_rect);
        }
        else if(w->connections.size() == 1)
        {
            w->isVert = isRectVert(w->rect, w->connections[0].con_rect);
        }
        else
        {
            w->isVert = isRectVert(w->rect);
        }
    }
}
#endif  // COMMENTED OUT: Used only in scanAll_old

// incremental calculation for scanline
#if 0  // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern
void DesignGeometry :: calculate_resistance(double                dLength, // scanline distance between 2 different patterns
                                            LGConductor*          cond,
                                            bool                  isX,     // scanline direction
                                            int                   spacing,
                                            std::vector<double> * parallelRes,
                                            int                   widthAgr)
{
    if(!cond)
        return;

    if(cond->net->use_ == NetUse::power || cond->net->use_ == NetUse::ground)
        return;

    if((isX && cond->isVert) || (!isX && !cond->isVert)) // считаем только вдоль проводника
    {
        DBG_PRINTF2("    calculate_resistance2: not along! Skipping. (net=%s dLength=%f cond=%p isX=%i isVert=%i)\n",
                   cond->net->name_.c_str(), dLength, cond, isX, cond->isVert);
        return;
    }
    TRecti r = cond->get_rect();

    double width = .0;
    if(parallelRes)
        width = widthAgr / static_cast<double>(def->get_dbu());
    else
        width = cond->isVert ? (r.width()  / static_cast<double>(def->get_dbu()))
                             : (r.height() / static_cast<double>(def->get_dbu()));
    DBG_PRINTF2("pvr calculate_resistance2: dLength=%f width=%f isX=%i net=%s cond=%p rect(%i %i %i %i)\n",
               dLength, width, isX, cond->net->name_.c_str(), cond, r.left, r.bottom, r.right, r.top);
    const layer_property * lp = 0;
    const conductor_layer * cl = 0;
    if(prc)
    {
        double resistance = .0;
        double resistivity = 0.0;
        double contact_resistance = .0;
        if(cond->is_wire())
        {
            LGWire* w = dynamic_cast<LGWire*>(cond);
            if(w->layer)
            {
                bool notSetInTechFile = false;
                cl = prc->get_conductor(techHelper_.conductorLayerIndex(w->layer->name()));
                if(!cl)
                    return;

                const Resistance * res = cl->get_resistance();
                Resistance::ResParams params;
                if(res)
                    DBG_PRINTF2("pvr calculate_resistance2: wire layer name=%s layer_num=%i res=%p res->type=%i\n",
                           w->layer->name().c_str(), prc->get_conductor_num(lefToTechLayerName(w->layer->name())), res, res->type());
                if(!res)
                {
                    notSetInTechFile = true;
                    // error message?
                }
                else if(res->type() == Resistance::RES_BY_CONST)
                {
                    if(parallelRes)
                    {
                        double parRes = dLength * res->value() / width;
                        parallelRes->push_back(parRes);
                    }
                    else
                    {
                        cond->resistanceIncr += dLength * res->value() / width;
                        DBG_PRINTF2("pvr calculate_resistance2: RES_BY_CONST: wire layer name=%s layer_num=%i res->value=%f cond->resistanceIncr=%f dLength=%f width=%f net=%s\n",
                                   w->layer->name().c_str(), prc->get_conductor_num(lefToTechLayerName(w->layer->name())), res->value(), cond->resistanceIncr, dLength, width, cond->net->name_.c_str());
                    }
                }
                else if(res->type() == Resistance::RES_BY_SI_WIDTH)
                {
                    params.width = width;
                    if(parallelRes)
                    {
                        double parRes = (dLength * res->value(&params));
                        parallelRes->push_back(parRes);
                        DBG_PRINTF2("pvr calculate_resistance2: RES_BY_SI_WIDTH_1: wire layer name=%s res->value=%f parallelRes->back=%f dLength=%f width=%f net=%s\n",
                                   w->layer->name().c_str(), res->value(&params), parallelRes->back(), dLength, width, cond->net->name_.c_str());
                    }
                    else
                    {
                        cond->resistanceIncr += (dLength * res->value(&params) / width);
                        //cond->resistanceIncr += (dLength * res->value(&params) / (width * cl->get_thickness()));
                        //cond->resistanceIncr += (dLength * res->value(&params));
                        DBG_PRINTF2("pvr calculate_resistance2: RES_BY_SI_WIDTH_2: wire layer name=%s layer_num=%i res->value=%f cond->resistanceIncr=%f dLength=%f width=%f net=%s\n",
                                   w->layer->name().c_str(), prc->get_conductor_num(lefToTechLayerName(w->layer->name())), res->value(&params), cond->resistanceIncr, dLength, width, cond->net->name_.c_str());
                    }
                }
                else if(res->type() == Resistance::RHO_BY_SI_WIDTH_THICNESS)
                {
                    params.width = width;
                    params.thickness = cl->get_thickness();
                    if(parallelRes)
                    {
                        double parRes = (dLength * res->value(&params));
                        parallelRes->push_back(parRes);
                    }
                    else
                    {
                        cond->resistanceIncr += dLength * res->value(&params);
                    }
                }
                else if(res->type() == Resistance::RHO_BY_WIDTH_SPACING)
                {
                    params.width = width;
                    params.spacing = spacing / static_cast<double>(def->get_dbu());
                    if(parallelRes)
                    {
                        double parRes = (dLength * res->value(&params));
                        parallelRes->push_back(parRes);
                    }
                    else
                    {
                        cond->resistanceIncr += dLength * res->value(&params);
                    }
                }
                else
                {
                    notSetInTechFile = true;
                    // error message?
                }

                if(notSetInTechFile)
                {
                    resistance = w->layer->resistance();
                    if(parallelRes)
                    {
                        double parRes = dLength * resistance / width;
                        parallelRes->push_back(parRes);
                    }
                    else
                    {
                        cond->resistanceIncr += dLength * resistance / width;
                    }
                }
                DBG_PRINTF2("    calculate_resistance2: wire layer name=%s layer_num=%i dLength=%f width=%f isVert=%i origin(%i, %i) notSetInTechFile=%i resistivity=%f resistance=%f\n",
                           w->layer->name().c_str(), prc->get_conductor_num(lefToTechLayerName(w->layer->name())), dLength, width, cond->isVert, r.left, r.bottom, notSetInTechFile, resistivity, resistance);
            }
        }
        else if(cond->is_via())
        {
            // TODO: Direction not defined.. probably needs flag in LGVia against double counting.
            // TODO: Also needs to know if path is realy goes through via, not just touches it.

            LGVia* v = dynamic_cast<LGVia*>(cond);
            if(v && v->via)
            {
                for(const TVia::Layer& l : v->via->layers())
                {
                    resistivity = .0;
                    contact_resistance = .0;
                    bool notSetInTechFile = false;
                    const via* cv = prc->get_via(techHelper_.techLayerName(l.layer()->name()));
                    if(cv)
                    {
                        const Resistance * res = cv->get_resistance();
                        Resistance::ResParams params;
                        if(!res)
                        {
                            notSetInTechFile = true;
                            // error message?
                        }
                        else if(res->type() == Resistance::RES_BY_CONST)
                        {
                            if(parallelRes)
                            {
                                parallelRes->push_back(res->value());
                            }
                            else
                            {
                                cond->resistanceIncr = res->value(); // todo: how to get via array count?
                                DBG_PRINTF2("pvr calculate_resistance2: via layer name=%s layer_num=%i res->value=%f cond->resistanceIncr=%f\n",
                                           l.layer()->name().c_str(), prc->get_via_num(lefToTechLayerName(l.layer()->name())), res->value(), cond->resistanceIncr);
                            }
                        }
                        else
                        {
                            notSetInTechFile = true;
                        }
                        break;
                    }
                    DBG_PRINTF2("    calculate_resistance2: via layer name=%s layer_num=%i resistance_=%f resistivity=%f contact_resistance=%f\n",
                                l.layer()->name().c_str(), prc->get_via_num(l.layer()->name()), l.layer()->resistance(), resistivity, contact_resistance);
                }
            }
        }

        DBG_PRINTF2("    calculate_resistance2: Rincr=%f R=%f length=%f width=%f resistivity=%f cond=%p net=%s\n",
                   cond->resistanceIncr, cond->resistance, dLength, width, resistivity, cond, cond->net->name_.c_str());
    }
}
#endif  // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern

// incremental calculation for scanline
#if 0  // COMMENTED OUT: Never used
void DesignGeometry :: calculate_resistance_old(int          dLength, // scanline distance between 2 different patterns
                                                LGConductor* cond,
                                                bool         isX)     // scanline direction
{
    if(!cond)
        return;
    if((isX && cond->isVert) || (!isX && !cond->isVert)) // считаем только вдоль проводника
    {
        DBG_PRINTF2("    calculate_resistance2: not along! Skipping. (net=%s dLength=%i cond=%p isX=%i isVert=%i)\n",
                   cond->net->name_.c_str(), dLength, cond, isX, cond->isVert);
        return;
    }
    TRecti r = cond->get_rect();
    DBG_PRINTF2("pvr calculate_resistance2: dLength=%i isX=%i net=%s cond=%p rect(%i %i %i %i)\n",
               dLength, isX, cond->net->name_.c_str(), cond, r.left, r.bottom, r.right, r.top);

    int width = cond->isVert ? r.width() : r.height();
    const layer_property * lp = 0;
    const conductor_layer * cl = 0;
    if(prc)
    {
        double resistance = .0;
        double resistivity = 0.0;
        double contact_resistance = .0;
        if(cond->is_wire())
        {
            LGWire* w = dynamic_cast<LGWire*>(cond);
            if(w->layer)
            {
                bool notSetInICT = true;
                cl = prc->get_conductor(techHelper_.techLayerName(w->layer->name()));
                if(cl)
                {
                    lp = cl->get_property_ptr("resistivity");
                    if(lp)
                    {
                        resistivity = lp->get_double();
                        cond->resistanceIncr += static_cast<double>(dLength) * resistivity / static_cast<double>(width);
                        notSetInICT = false;
                    }
                }
                if(notSetInICT)
                {
                    resistance = w->layer->resistance();
                    cond->resistanceIncr += static_cast<double>(dLength) * resistance / static_cast<double>(width);
                }
                DBG_PRINTF2("    calculate_resistance2: wire layer name=%s layer_num=%i dLength=%i width=%i isVert=%i origin(%i, %i) notSetInICT=%i resistivity=%f resistance=%f\n",
                           w->layer->name().c_str(), prc->get_conductor_num(lefToTechLayerName(w->layer->name())), dLength, width, cond->isVert, r.left, r.bottom, notSetInICT, resistivity, resistance);
            }
        }
        else if(cond->is_via())
        {
            // not sure: direction not defined..

            LGVia* v = dynamic_cast<LGVia*>(cond);
            if(v && v->via)
            {
                if(v->via->layers().front().layer())
                {
                    resistivity = v->via->layers().front().layer()->resistance();
                    // todo: choose resistance_per_cat_ when needed
                }
                for(const TVia::Layer& l : v->via->layers())
                {
                    resistivity = .0;
                    contact_resistance = .0;
                    const via* cv = prc->get_via(l.layer()->name());
                    if(cv)
                    {
                        lp = cv->get_property_ptr("resistivity");
                        if(lp)
                        {
                            resistivity = lp->get_double();
                        }
                        lp = cv->get_property_ptr("contact_resistance");
                        if(lp)
                        {
                            contact_resistance = lp->get_double();
                        }
                    }
                    if(prc->get_via_num(l.layer()->name()) > -1)
                    {
                        cond->resistanceIncr = contact_resistance;
                        break;
                    }
                    DBG_PRINTF2("    calculate_resistance2: via layer name=%s layer_num=%i resistance_=%f resistivity=%f contact_resistance=%f\n",
                               l.layer()->name().c_str(), prc->get_via_num(l.layer()->name()), l.layer()->resistance(), resistivity, contact_resistance);
                }
            }
        }

        DBG_PRINTF2("    calculate_resistance2: Rincr=%f R=%f length=%i width=%i resistivity=%f cond=%p net=%s\n",
                   cond->resistanceIncr, cond->resistance, dLength, width, resistivity, cond, cond->net->name_.c_str());
    }

    // todo: for other properties
}
#endif  // COMMENTED OUT: Never used

// calculation for whole conductor rectangle
void DesignGeometry :: calculate_resistance(LGConductor* cond)
{
    if(!cond)
        return;

    const layer_property * lp = 0;
    const conductor_layer * cl = 0;
    if(prc)
    {
        double resistance = .0;
        double resistivity = .0;
        double contact_resistance = .0;
        if(cond->is_wire())
        {
            LGWire* w = dynamic_cast<LGWire*>(cond);
            if(w->layer)
            {
                TRecti r = cond->get_rect();
                int width  = cond->isVert ? r.width() : r.height();
                int length = cond->isVert ? r.height() : r.width();
                bool notSetInICT = true;
                cl = prc->get_conductor(techHelper_.techLayerName(w->layer->name()));
                if(cl)
                {
                    lp = cl->get_property_ptr("resistivity");
                    if(lp)
                    {
                        resistivity = lp->get_double();
                        cond->resistance = static_cast<double>(length) * resistivity / static_cast<double>(width);
                        notSetInICT = false;
                    }

                }

                if(notSetInICT)
                {
                    resistance = w->layer->resistance();
                    cond->resistance = static_cast<double>(length) * resistance / static_cast<double>(width);
                }

                DBG_PRINTF2("    calculate_resistance: wire layer name=%s layer_num=%i length=%i width=%i origin(%i, %i) resistance=%f resistivity=%f isVert=%i cond=%p net=%s\n",
                           w->layer->name().c_str(), prc->get_conductor_num(lefToTechLayerName(w->layer->name())), length, width, r.left, r.bottom, resistance, resistivity, cond->isVert, cond, cond->net->name_.c_str());

            }
        }
        else if(cond->is_via())
        {
            LGVia* v = dynamic_cast<LGVia*>(cond);
            if(v && v->via)
            {
                for(const TVia::Layer& l: v->via->layers())
                {
                    //resistance = v->via->layers().front().layer->resistance_;
                    resistivity = .0;
                    contact_resistance = .0;
                    const via* cv = prc->get_via(l.layer()->name());
                    if(cv)
                    {
                        lp = cv->get_property_ptr("resistivity");
                        if(lp)
                        {
                            resistivity = lp->get_double();
                        }
                        lp = cv->get_property_ptr("contact_resistance");
                        if(lp)
                        {
                            contact_resistance = lp->get_double();
                            cond->resistance = resistance;
                        }

                        lp = cv->get_property_ptr("area_resistance");
                        if(lp)
                        {
                            double scale = 1.0 / def->get_dbu();
                            double area_resistance = lp->get_double();
                            cond->resistance = area_resistance * v->get_rect().area() * scale * scale;

                        }

                    }
                }

                // todo: choose resistance_per_cat_ when needed or something else
            }
        }
        DBG_PRINTF2("    calculate_resistance: R=%f resistivity=%f contact_resistance=%f cond=%p net=%s\n",
            cond->resistance, resistivity, contact_resistance, cond, cond->net->name_.c_str());
    }
    // todo: for other properties
}

void DesignGeometry :: calculate_halo(LGConductor* cond)
{
    if(!cond)
        return;

    const  conductor_layer * cl = nullptr;
    double coeff                = 10.0;
    double maxHalo              = 50.0;
    int    layers_halo          = 1; // todo: to change to 2 later

    if(prc)
    {
        if(cond->is_wire())
        {
            LGWire* w = dynamic_cast<LGWire*>(cond);
            if(w->layer)
            {
                cl = prc->get_conductor(techHelper_.techLayerName(w->layer->name()));
                if(cl)
                {
                    double min_width   = cl->get_min_width();
                    double min_spacing = cl->get_min_spacing();
                    cond->haloD = std::min(coeff * (min_width + min_spacing), maxHalo);
                    cond->halo  = static_cast<int>(static_cast<double>(def->get_dbu()) * cond->haloD + .5);

                    // halo for layers
                    int layer_cond_num = techHelper_.conductorLayerIndex(w->layer->name());
                    if(layer_cond_num != -1)
                    {
                        w->upper_layer = layer_cond_num + layers_halo;
                        w->lower_layer = layer_cond_num - layers_halo;
                        if(w->lower_layer < 0)
                            w->lower_layer = 0;
                        int csz = static_cast<int>(prc->get_conductors_size());
                        if(w->upper_layer >= csz)
                            w->upper_layer = csz - 1;
                    }
                    else
                    {
                        w->upper_layer = -1;
                        w->lower_layer = -1;
                    }
                }
            }
        }
        else if(cond->is_via())
        {
            LGVia* v = dynamic_cast<LGVia*>(cond);
            if(v && v->via)
            {
                for(const TVia::Layer& l: v->via->layers())
                {
                    double min_width   = .0;
                    double min_spacing = .0;
                    const conductor_layer * cl   = 0;
                    int layer_cond_num = techHelper_.conductorLayerIndex(l.layer()->name());
                    if (layer_cond_num != -1) // only conductor layers
                    {
                        cl = prc->get_conductor(layer_cond_num);
                        if(cl)
                        {
                            min_spacing = cl->get_min_spacing();
                            min_width = cl->get_min_width();
                            cond->haloD = std::max(cond->haloD, std::min(coeff * (min_width + min_spacing), maxHalo)); // берём максимальное из всех слоёв via
                            cond->halo = static_cast<int>(static_cast<double>(def->get_dbu()) * cond->haloD + .5);
                        }

                        // halo for layers
                        v->upper_layer = std::max(layer_cond_num + layers_halo, v->upper_layer); // берём максимальное из всех слоёв via

                        if(v->lower_layer < 0) // if not set yet (-1)
                            v->lower_layer = layer_cond_num - layers_halo;
                        else
                            v->lower_layer = std::min(layer_cond_num - layers_halo, v->lower_layer); // берём минимальное из всех слоёв via
                        if(v->lower_layer < 0)
                            v->lower_layer = 0;
                    }
                }
                int csz = static_cast<int>(prc->get_conductors_size());
                if(v->upper_layer >= csz)
                    v->upper_layer = csz - 1;
            }
        }
    }
}

#if 0  // COMMENTED OUT: Used only in scan2
bool DesignGeometry :: sum_up_resistance(TNet * net)
{
    if(computeSimpleRes)
        return false;
    int sgmnt = 0;
    bool found = false;

    for(auto & c : get_design_wires())
    {
        LGWire * w = c;
        if(c->net->use_ == NetUse::power || c->net->use_ == NetUse::ground)
            continue;
        if(w && w->net && w->net->name_ == net->name_ && w->connections.size() > 0)
        {
            sgmnt = c->segment_num;
            if(sgmnt > 0)
            {
                PortPair& pp = segments[sgmnt - 1];
                computed_resistance[c->net->name_][pp] += c->resistanceIncr;
            }
            found = true;
            //break; // select only first net wire instance
        }
    }

    // go through vias only if there was nothing found in wires
    if(!found)
    {
        for(auto & c : get_design_vias())
        {
            LGVia * v = c;
            if(c->net->use_ == NetUse::power || c->net->use_ == NetUse::ground)
                continue;
            if(v && v->net && v->net->name_ == net->name_ && v->connections.size() > 0)
            {
                sgmnt = c->segment_num;
                if(sgmnt > 0)
                {
                    PortPair& pp = segments[sgmnt - 1];
                    computed_resistance[c->net->name_][pp] += c->resistanceIncr;
                }
            }
        }
    }

    return true;
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Used only in scanAll_old
bool DesignGeometry :: sum_up_resistance_all()
{
    int sgmnt = 0;

    for(auto & c : get_design_wires())
    {
        LGWire * w = c;
        if(c->net->use_ == NetUse::power || c->net->use_ == NetUse::ground)
            continue;
        if(w && w->connections.size() > 0)
        {
            sgmnt = c->segment_num;
            if(sgmnt > 0)
            {
                PortPair& pp = segments[sgmnt - 1];
                computed_resistance[c->net->name_][pp] += c->resistanceIncr;
            }
        }
    }

    for(auto & c : get_design_vias())
    {
        LGVia * v = c;
        if(c->net->use_ == NetUse::power || c->net->use_ == NetUse::ground)
            continue;
        if(v && v->connections.size() > 0)
        {
            sgmnt = c->segment_num;
            if(sgmnt > 0)
            {
                PortPair& pp = segments[sgmnt - 1];
                computed_resistance[c->net->name_][pp] += c->resistanceIncr;
            }
        }

    }

    return true;
}
#endif  // COMMENTED OUT: Used only in scanAll_old

bool DesignGeometry :: walk_net_conductors(TNet * net)
{
    if(!net)
    {
        std::cerr << "Warning: no net selected. Please select net." << std::endl;
        return false;
    }
    int i = 0;
    int sgmnt = 0;
    agressor_net = net;
    std :: set<LGConductor*> visit_conds;
    std :: list<LGConductor*> conds;

    std :: map<int, std :: pair<std :: set<PortPair>, double>> segment_cache;
    std :: set<LGPinConnection*, LGPinConnectionPtrComparator> pins;

    const TBbox2Di dieBB = def->get_die_area();
    TRecti boundary(0, 0, 0, 0);
    wireBoundary = boundary;
    bool found = false;
    for(auto & c : get_design_wires())
    {
        LGWire * w = c;
        if(w && w->net && w->net->name_ == net->name_ && w->connections.size() > 0)
        {
            std :: stringstream str;
            str << c;
            TRecti r = w->get_rect();
            if(wireBoundary.area() == 0)
                wireBoundary = r;
            else
                wireBoundary.Enlarge(r);
            int size = c->connections.size();
            for(int j = 0; j < size; ++j)
            {
                LGConnection* con0 = &(c->connections[j]);
                // go along the conductor
                while(1)
                {
                    LGConductor* cond = con0->get_conductor();
                    if(!cond)
                        break;

                    if(visit_conds.find(cond) == visit_conds.end())
                    {
                        std :: stringstream str2;
                        str2 << cond;
                        r = cond->get_rect();
                        wireBoundary.Enlarge(r);
                        TRecti con_rect = con0->con_rect;
                        visit_conds.insert(cond);

                        const LGConnection* con_next = cond->get_next_connection(con0->connection_hash);
                        if(con_next)
                        {
                            TRecti con_rect_next = con_next->con_rect;
                            cond->isVert = isConductorVertical(con_rect, con_rect_next);
                            calculate_halo(cond);

                            calculate_resistance(cond); // for debug
                            if(computeSimpleRes)
                            {
                                calculate_resistance(cond);
                                //computed_resistance_cond[ConnectionPair(con0, const_cast<LGConnection *>(con_next))] = cond->resistance;

                                sgmnt = cond->segment_num;
                                if(segment_cache[sgmnt].first.empty())
                                {
                                    if(con0->is_port())
                                    {
                                        pins.insert(con0->port_connection);
                                    }
                                    if(con_next->is_port())
                                    {
                                        pins.insert(con_next->port_connection);
                                    }
                                    if(pins.size() == 2)
                                    {
                                        std::set<LGPinConnection*>::iterator it = pins.begin();
                                        LGPinConnection* p1 = *it;
                                        ++it;
                                        LGPinConnection* p2 = *it;
                                        PortPair pp(p1, p2, w->net->id_);
                                        segment_cache[sgmnt].first.insert(pp);
                                    }
                                }
                                segment_cache[sgmnt].second += cond->resistance;
                            }
                            con0 = const_cast<LGConnection *>(con_next);
                        }
                        else
                        {
                            break;
                        }
                    }
                    else // visited
                    {
                        const LGConnection * con_next = cond->get_next_connection(con0->connection_hash);
                        if(con_next)
                        {
                            con0 = const_cast<LGConnection *>(con_next);
                        }
                        else
                        {
                            break;
                        }
                        continue;
                    }

                }
            }
            found = true;
            break; // select only first net wire instance
        }
        ++i;
    }

    // go through vias only if there was nothing found in wires
    if(!found)
    {
        for(auto & c : get_design_vias())
        {
            // todo: go through vias if no wires found
            LGVia * v = c;
            if(v && v->net->name_ == net->name_ && v->connections.size() > 0)
            {

            }
            break;
        }
    }

    if(computeSimpleRes)
    {
        for (const auto& [sgmnt, data] : segment_cache){
            const PortPair& pp = *(data.first.begin());
            computed_resistance[net->name_][pp] = data.second;
        }
    }

    double scaling = static_cast<double>(def->get_dbu());
    //haloD = prc->get_total_thickness() * 2.0;
    haloD = prc->get_total_thickness() / 8.0;
    halo  = std::ceil(scaling * haloD + 0.5);

    return true;
}

#if 0  // COMMENTED OUT: Used only in construct_vertical_pattern2 (which is used only in scan2)
void DesignGeometry :: get_vertical_pattern_windows2(std::map<int, MetalProfile> &                  scanline,
                                                     std::list<std::pair<TRecti, LGConductor*>> &   agrConductors,
                                                     std::vector<std::map<int, MetalProfile>> &     pattern_windows,
                                                     std::vector<std::pair<TRecti, LGConductor*>> & win_agr_nets_conductors,
                                                     bool                                           isX)
{
    std::vector<std::pair<int,int>> windows;
    std::vector<std::pair<TRecti, LGConductor*>> windows_agr_nets_conductors;

    // Определяем окна
    for(std::list<std::pair<TRecti, LGConductor*>>::iterator it_agr=agrConductors.begin();
         it_agr!=agrConductors.end(); ++it_agr)
    {
        int lower = 0;
        int upper = 0;
        LGConductor* c_agr = it_agr->second;

        if(!c_agr)
            continue;

        if(c_agr->is_wire())
        {
            LGWire* w = dynamic_cast<LGWire*>(c_agr);
            TRecti r(w->get_rect());
            if(isX)
            {
                lower = r.bottom - w->halo; // todo: what is the min/max value? Needs to not go out of boundary
                upper = r.top    + w->halo;
            }
            else
            {
                lower = r.left  - w->halo;
                upper = r.right + w->halo;
            }
        }
        else if(c_agr->is_via())
        {
            LGVia * v = dynamic_cast<LGVia*>(c_agr);
            if(isX)
            {
                lower = it_agr->first.bottom - v->halo; // todo: what is the min/max walue? Needs to not go out of boundary
                upper = it_agr->first.top    + v->halo;
            }
            else
            {
                lower = it_agr->first.left  - v->halo;
                upper = it_agr->first.right + v->halo;
            }
        }

        if(windows.empty())
        {
            windows.push_back(std::make_pair(lower, upper));
            windows_agr_nets_conductors.push_back(std::make_pair(it_agr->first, c_agr));
            continue;
        }

        // смотрим пересечения с уже добавленными окнами
        bool noMatch = true;
        for(int i = 0; i < windows.size(); i++)
        {
            if(    lower > windows[i].first && lower < windows[i].second
                && upper > windows[i].first && upper < windows[i].second) // полностью внутри окна, ничего не меняем
            {
                noMatch = false;
                break;
            }
            else if(lower > windows[i].first && lower < windows[i].second
                     && upper > windows[i].second) // только нижняя граница внутри окна
            {
                if((upper - lower) > (windows[i].second - windows[i].first))
                {
                    windows_agr_nets_conductors[i] = std::make_pair(it_agr->first, c_agr); // заменяем на больший
                }
                windows[i].second = upper; // расширим верхнюю границу
                noMatch = false;
                break;
            }
            else if(upper > windows[i].first && upper < windows[i].second
                     && lower < windows[i].first) // только верхняя граница внутри окна
            {
                if((upper - lower) > (windows[i].second - windows[i].first))
                {
                    windows_agr_nets_conductors[i] = std::make_pair(it_agr->first, c_agr); // заменяем на больший
                }
                windows[i].first = lower; // расширим нижнюю границу
                noMatch = false;
                break;
            }
            else if(lower < windows[i].first && upper > windows[i].second) // окно полностью внутри
            {
                windows[i].first = lower; // расширим нижнюю границу
                windows[i].second = upper; // расширим верхнюю границу
                windows_agr_nets_conductors[i] = std::make_pair(it_agr->first, c_agr); // заменяем на больший
                noMatch = false;
                break;
            }
        }
        if(noMatch) // вне всех добавленных окон, добавим новое
        {
            windows.push_back(std::make_pair(lower, upper));
            windows_agr_nets_conductors.push_back(std::make_pair(it_agr->first, c_agr));
        }
    }

    // добавляем проводники в окна
    for(int i = 0; i < windows.size(); i++)
    {
        int lower = windows[i].first;
        int upper = windows[i].second;
        std::map<int, MetalProfile> pattern_win;
        bool notEmpty = false;

        for(std::map<int, MetalProfile>::iterator it=scanline.begin(); it!=scanline.end(); ++it)
        {
            int layerNum = it->first;
            MetalProfile& mp = it->second;
            MetalProfile mpWin;
            pattern_win[layerNum] = mpWin;
            for(MetalProfile::Iterator it_mp(mp.begin()); it_mp!=mp.end(); ++it_mp)
            {
                int low_mp = (*it_mp)->low;
                int up_mp  = (*it_mp)->up;
                if(up_mp < lower || low_mp > upper)
                    continue;

                pattern_win[layerNum].add((*it_mp)->c, low_mp, up_mp);
                notEmpty = true;
            }
        }
        if(!pattern_win.empty() && notEmpty)
        {
            pattern_windows.push_back(pattern_win);
            win_agr_nets_conductors.push_back(windows_agr_nets_conductors[i]);
        }
    }
}
#endif  // COMMENTED OUT: Used only in construct_vertical_pattern2

#if 0  // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern (both disabled)
void DesignGeometry :: save_vertical_pattern_to_xml(ConductorConf2D& cc2d, bool isX, int coord, int coord2, int winID, int winID2, int partNum)
{
    std::string isXstr = "Y_";
    if(isX)
        isXstr = "X_";
    std::string fname;
    if(cwd.size() > 0) {
        std::string tmpDir = cwd + "/tmp";
        struct stat s;
        if(!(stat(tmpDir.c_str(), &s) == 0 && s.st_mode & S_IFDIR))
        {
            if (mkdir(tmpDir.c_str(), S_IRWXU|S_IRGRP|S_IXGRP) != 0)
                tmpDir = cwd;
        }
        fname = tmpDir + "/pat_";
    }
    else {
        fname = "pat_";
    }
    std::string delim = "_";
    if(winID < 10)
        delim += "0";
    if(winID2 == -1)
    {
        fname += isXstr + std::to_string(coord) + "_" + std::to_string(coord2) + delim + std::to_string(winID) + ".xml";
    }
    else
    {
        std::string delim2 = "_";
        if(winID2 < 10)
            delim2 += "000";
        else if(winID2 < 100)
            delim2 += "00";
        else if(winID2 < 1000)
            delim2 += "0";

        if(partNum == -1)
        {
            fname += isXstr + std::to_string(coord) + "_" + std::to_string(coord2)
                     + delim + std::to_string(winID) + delim2 + std::to_string(winID2) + ".xml";
        }
        else
        {
            std::string delim3 = "_";
            if(partNum < 10)
                delim3 += "000";
            else if(partNum < 100)
                delim3 += "00";
            else if(partNum < 1000)
                delim3 += "0";
            fname += isXstr + std::to_string(coord) + "_" + std::to_string(coord2)
                     + delim + std::to_string(winID) + delim2 + std::to_string(winID2)
                     + delim3 + std::to_string(partNum) + ".xml";
        }
    }

    DBG_PRINTF("паттерн xml: %s\n", fname.c_str());
    cc2d.write_conf_tofile(fname, prc);
}
#endif  // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern

#if 0  // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern (both disabled)
void DesignGeometry :: save_vertical_pattern_to_gnuplot(ConductorConf2D& cc2d, bool isX, int coord, int coord2, int winID, int winID2, int partNum)
{
    // Save for gnuplot script like this:
    //   set size 1.0, 1.0
    //   plot "tmp/pat_X_379830_01.met.dat" w l lw 1 lt 7

    std::string isXstr = "Y_";
    if(isX)
        isXstr = "X_";
    std::string fname;
    if(cwd.size() > 0) {
        std::string tmpDir = cwd + "/tmp";
        struct stat s;
        if(!(stat(tmpDir.c_str(), &s) == 0 && s.st_mode & S_IFDIR))
        {
            if (mkdir(tmpDir.c_str(), S_IRWXU|S_IRGRP|S_IXGRP) != 0)
                tmpDir = cwd;
        }
        fname = tmpDir + "/pat_";
    }
    else {
        fname = "pat_";
    }
    std::string delim = "_";
    if(winID < 10)
        delim += "0";
    if(winID2 == -1)
    {
        fname += isXstr + std::to_string(coord) + "_" + std::to_string(coord2) + delim + std::to_string(winID);
    }
    else
    {
        std::string delim2 = "_";
        if(winID2 < 10)
            delim2 += "000";
        else if(winID2 < 100)
            delim2 += "00";
        else if(winID2 < 1000)
            delim2 += "0";

        if(partNum == -1)
        {
            fname += isXstr + std::to_string(coord) + "_" + std::to_string(coord2)
                     + delim + std::to_string(winID) + delim2 + std::to_string(winID2);
        }
        else
        {
            std::string delim3 = "_";
            if(partNum < 10)
                delim3 += "000";
            else if(partNum < 100)
                delim3 += "00";
            else if(partNum < 1000)
                delim3 += "0";
            fname += isXstr + std::to_string(coord) + "_" + std::to_string(coord2)
                     + delim + std::to_string(winID) + delim2 + std::to_string(winID2)
                     + delim3 + std::to_string(partNum);
        }
    }
    DBG_PRINTF("паттерн plt: %s\n", fname.c_str());

    std::ofstream met(fname + ".met.dat");
    //std::ofstream die(fname + ".die.dat");

    int agr_net = cc2d.get_agressor_net_num();
    for(size_t i = 0; i < cc2d.get_conductors_size(); i++)
    {
        drawn_conductor_piece2d dc = cc2d.get_drawn_conductor_piece(i);
        double height  = prc->get_conductor(dc.metal_num)->get_height();
        double thickness = prc->get_conductor(dc.metal_num)->get_thickness();
        double x1 = dc.pos - dc.width / 2.0;
        double x2 = dc.pos + dc.width / 2.0;
        double y1 = height;
        double y2 = height + thickness;
        met << x1 << " " << y1 << std::endl
            << x2 << " " << y1 << std::endl << std::endl; // нижнее
        met << x1 << " " << y2 << std::endl
            << x2 << " " << y2 << std::endl << std::endl; // верхнее
        met << x1 << " " << y1 << std::endl
            << x1 << " " << y2 << std::endl << std::endl; // левое
        met << x2 << " " << y1 << std::endl
            << x2 << " " << y2 << std::endl << std::endl; // правое
    }
}
#endif  // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern

#if 0 // debug pattern dumping
void DesignGeometry :: save_pattern_to_xml(ConductorConf2D& cc2d, bool isX, int ln, int coord, int coord2, std::string descr, int delta, double cap)
{
    std::string isXstr = "Y_";
    if(isX)
        isXstr = "X_";
    std::string fname;
    if(cwd.size() > 0) {
        std::string tmpDir = cwd + "/tmp";
        struct stat s;
        if(!(stat(tmpDir.c_str(), &s) == 0 && s.st_mode & S_IFDIR))
        {
            if (mkdir(tmpDir.c_str(), S_IRWXU|S_IRGRP|S_IXGRP) != 0)
                tmpDir = cwd;
        }
        fname = tmpDir + "/pat_";
    }
    else {
        fname = "pat_";
    }

    fname += isXstr + std::to_string(ln) + std::to_string(coord) + "_" + std::to_string(coord2) + "_"
            + descr + "_" + std::to_string(delta) + "_" + std::to_string(cap) + ".xml";
    printf("паттерн xml: %s\n", fname.c_str()); fflush(stdout);
    cc2d.write_conf_tofile(fname, prc);
}
#endif

#if 0  // COMMENTED OUT: Used only in scan2
void DesignGeometry :: construct_vertical_pattern2(std::map<int, MetalProfile>& lmp,
                                                  std::list<std::pair<TRecti, LGConductor*>>& agrConductors,
                                                  TNet * agrNet,
                                                  bool   isX,
                                                  int    delta,
                                                  int    coord,
                                                  bool   computeC)
{
    int layerNum = -1;
    int width = 0;
    double scaling = static_cast<double>(def->get_dbu());
#ifdef DBG_PATTERN_NORMALISATION_NO
    scaling = 1.0;
#endif

    std::vector<std::map<int, MetalProfile>> pattern_windows;
    std::vector<std::pair<TRecti, LGConductor*>> windows_agr_nets_conductors;
    get_vertical_pattern_windows2(lmp,
                                  agrConductors,
                                  pattern_windows,
                                  windows_agr_nets_conductors,
                                  isX);

    for(std::list<std::pair<TRecti, LGConductor*>>::iterator it=agrConductors.begin(); it!=agrConductors.end(); ++it)
    {
        calculate_resistance(delta, it->second, isX, 0); // to do - move to the place where spacing could be known
    }

    for(int i = 0; i < pattern_windows.size(); i++)
    {
        ConductorConf2D cc2d;
        cc2d.set_agressor_net_num(agrNet->id_);
        std::map<int, MetalProfile>& window = pattern_windows[i];
        LGConductor* ac = windows_agr_nets_conductors[i].second;
        TRecti r(ac->get_rect());
        TVec2i center = windows_agr_nets_conductors[i].first.center(); // центр паттерна
        int patCenter = isX ? center.y : center.x;
#ifdef DBG_PATTERN_NORMALISATION_NO
        patCenter = 0;
#endif
        for(std::map<int, MetalProfile>::iterator it=window.begin(); it!=window.end(); ++it)
        {
            int layerNum = it->first;
            MetalProfile& mp = it->second;
            for(MetalProfile::Iterator it_mp(mp.begin()); it_mp!=mp.end(); ++it_mp)
            {
                int low_mp = (*it_mp)->low;
                int up_mp  = (*it_mp)->up;
                width = up_mp - low_mp;
                LGConductor* c = (*it_mp)->c;
                if(!c)
                    continue;

                drawn_conductor_piece2d dc((low_mp - patCenter + width / 2) / scaling,
                                           width / scaling,
                                           c->net->id_,
                                           layerNum);
                cc2d.add_drawn_conductor_piece(dc);
            }
        }

        ++patCnt;
#ifdef EXT_DEBUG_FILES // Сохраняем паттерн для отладки
        save_vertical_pattern_to_xml(cc2d, isX, coord, patCenter, i + 1);
        save_vertical_pattern_to_gnuplot(cc2d, isX, coord, patCenter, i + 1);
#endif

        if(computeC)
        {
            // Вычисляем ёмкости
            BemFieldSolver2d bem;
            std::map< std::pair<int,int>, double > ntl;
            const double tolerance = 0.05;
            if(bem.BEM2DExtractor(cc2d, prc, agrNet->id_, ntl, tolerance))
            {
                // пишем результат в аггрессив нет кондуктор
                DBG_PRINTF("pvr construct_vertical_pattern2: patCnt=%u agr_net_name=%s - ёмкости найдены\n", patCnt, agrNet->name_.c_str());
            //    for (std::map< std::pair<int,int>, double >::iterator it=ntl.begin(); it!=ntl.end(); ++it)
            //        std::cout << "  " << it->first.first << "," << it->first.second << " => " << it->second << '\n';
            }
            else
            {
                DBG_PRINTF("pvr construct_vertical_pattern2: patCnt=%u agr_net_name=%s - ёмкости не найдены\n", patCnt, agrNet->name_.c_str());
            }
        }
    }
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Used only in split_vertical_pattern
int DesignGeometry :: getTypeOfPattern(ConductorConf2D& cc2d)
{
    std::vector<drawn_conductor_piece2d>& conds1 = cc2d.get_conductors();
    int agrNet = cc2d.get_agressor_net_num();
    std::cout << "pvr unsorted (agrNet=" << agrNet << "):\n";
    int agrLayer = -1;
    for(auto & dc : conds1)
    {
        std::cout << dc;
        if(dc.net_number == agrNet)
        {
            agrLayer = dc.metal_num; // agressor is first, so break
            break;
        }
    }

    cc2d.sort_conductors();
    std::vector<drawn_conductor_piece2d>& conds = cc2d.get_conductors();
    std::cout << "pvr sorted:\n";
    std::map<int, std::vector<int>> condsByLayer;
    std::map<int, std::vector<int>> agressorsByLayer;
    int i = 0;
    for(auto & dc : conds)
    {
        std::cout << dc;
        //condsByLayer[dc.metal_num].push_back(dc);
        condsByLayer[dc.metal_num].push_back(i);
        if(dc.net_number == agrNet)
        {
            agressorsByLayer[dc.metal_num].push_back(i);
        }
        ++i;
    }

    // Маска паттерна строится в соответствии со следующей схемой:
    //
    // 20 21 22 23 24  - condsByLayer[agrLayer + 2]
    // 15 16 17 18 19  - condsByLayer[agrLayer + 1]
    // 11 12  0 13 14  - condsByLayer[agrLayer]
    //  6  7  8  9 10  - condsByLayer[agrLayer - 1]
    //  1  2  3  4  5  - condsByLayer[agrLayer - 2]


    int pattType = -1;

    int pattMask01 = 1;
    int pattMask02 = 1 << 1;
    int pattMask03 = 1 << 2;
    int pattMask04 = 1 << 3;
    int pattMask05 = 1 << 4;
    int pattMask06 = 1 << 5;
    int pattMask07 = 1 << 6;
    int pattMask08 = 1 << 7;
    int pattMask09 = 1 << 8;
    int pattMask10 = 1 << 9;
    int pattMask11 = 1 << 10;
    int pattMask12 = 1 << 11;
    int pattMask13 = 1 << 12;
    int pattMask14 = 1 << 13;
    int pattMask15 = 1 << 14;
    int pattMask16 = 1 << 15;
    int pattMask17 = 1 << 16;
    int pattMask18 = 1 << 17;
    int pattMask19 = 1 << 18;
    int pattMask20 = 1 << 19;
    int pattMask21 = 1 << 20;
    int pattMask22 = 1 << 21;
    int pattMask23 = 1 << 22;
    int pattMask24 = 1 << 23;

    unsigned agrIdx = 0;

    if(agressorsByLayer.size() == 1)
    {
        if(agressorsByLayer[agrLayer].size() == 1)
        {
            if(condsByLayer[agrLayer].size() == 1)
                pattType = 0;
            else if(condsByLayer[agrLayer].size() == 2)
            {
                if(conds[condsByLayer[agrLayer][0]].net_number == agrNet)
                    pattType = pattMask13;
                else {
                    pattType = pattMask12;
                    agrIdx = 1;
                }
            }
            else if(condsByLayer[agrLayer].size() == 3)
            {
                if(conds[condsByLayer[agrLayer][0]].net_number == agrNet)
                    pattType = pattMask13 | pattMask14;
                else if(conds[condsByLayer[agrLayer][1]].net_number == agrNet) {
                    pattType = pattMask12 | pattMask13;
                    agrIdx = 1;
                }
                else if(conds[condsByLayer[agrLayer][2]].net_number == agrNet) {
                    pattType = pattMask11 | pattMask12;
                    agrIdx = 2;
                }
            }
            else if(condsByLayer[agrLayer].size() == 4)
            {
                if(conds[condsByLayer[agrLayer][1]].net_number == agrNet) {
                    pattType = pattMask12 | pattMask13 | pattMask14;
                    agrIdx = 1;
                }
                else if(conds[condsByLayer[agrLayer][2]].net_number == agrNet) {
                    pattType = pattMask11 | pattMask12 | pattMask13;
                    agrIdx = 2;
                }
            }
            else if(condsByLayer[agrLayer].size() == 5)
            {
                if(conds[condsByLayer[agrLayer][2]].net_number == agrNet) {
                    pattType = pattMask11 | pattMask12 | pattMask13 | pattMask14;
                    agrIdx = 2;
                }
            }

            // if(condsByLayer.size() == 2)
            // {
                if(const auto& f = condsByLayer.find(agrLayer - 1); f != condsByLayer.end())
                {
                    if(condsByLayer[agrLayer - 1].size() > 0)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 1][0]]))
                            pattType |= pattMask08;
                        else if(conds[condsByLayer[agrLayer - 1][0]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                            pattType |= pattMask07;
                        else
                            pattType |= pattMask09;
                    }
                    if(condsByLayer[agrLayer - 1].size() > 1)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 1][1]]))
                        {
                            if(pattType & pattMask08)
                                return -1;
                            pattType |= pattMask08;
                        }
                        else if(conds[condsByLayer[agrLayer - 1][1]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask07)
                                pattType |= pattMask06;
                            else
                                pattType |= pattMask07;
                        }
                        else
                        {
                            if(pattType & pattMask09)
                                pattType |= pattMask10;
                            else
                                pattType |= pattMask09;
                        }
                    }
                    if(condsByLayer[agrLayer - 1].size() > 2)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 1][2]]))
                        {
                            if(pattType & pattMask08)
                                return -1;
                            pattType |= pattMask08;
                        }
                        else if(conds[condsByLayer[agrLayer - 1][2]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask07)
                            {
                                if(pattType & pattMask06)
                                    return -1;
                                pattType |= pattMask06;
                            }
                            else
                                pattType |= pattMask07;
                        }
                        else
                        {
                            if(pattType & pattMask09)
                            {
                                if(pattType & pattMask10)
                                    return -1;
                                pattType |= pattMask10;
                            }
                            else
                                pattType |= pattMask09;
                        }
                    }
                    if(condsByLayer[agrLayer - 1].size() > 3)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 1][3]]))
                        {
                            if(pattType & pattMask08)
                                return -1;
                            pattType |= pattMask08;
                        }
                        else if(conds[condsByLayer[agrLayer - 1][3]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask07)
                            {
                                if(pattType & pattMask06)
                                    return -1;
                                pattType |= pattMask06;
                            }
                            else
                                pattType |= pattMask07;
                        }
                        else
                        {
                            if(pattType & pattMask09)
                            {
                                if(pattType & pattMask10)
                                    return -1;
                                pattType |= pattMask10;
                            }
                            else
                                pattType |= pattMask09;
                        }
                    }
                    if(condsByLayer[agrLayer - 1].size() > 4)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 1][4]]))
                        {
                            if(pattType & pattMask08)
                                return -1;
                            pattType |= pattMask08;
                        }
                        else if(conds[condsByLayer[agrLayer - 1][4]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask07)
                            {
                                if(pattType & pattMask06)
                                    return -1;
                                pattType |= pattMask06;
                            }
                            else
                                pattType |= pattMask07;
                        }
                        else
                        {
                            if(pattType & pattMask09)
                            {
                                if(pattType & pattMask10)
                                    return -1;
                                pattType |= pattMask10;
                            }
                            else
                                pattType |= pattMask09;
                        }
                    }
                    if(condsByLayer[agrLayer - 1].size() > 5)
                    {
                        return -1;
                    }
                }
                if(const auto& f = condsByLayer.find(agrLayer - 2); f != condsByLayer.end())
                {
                    if(condsByLayer[agrLayer - 2].size() > 0)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 2][0]]))
                            pattType |= pattMask03;
                        else if(conds[condsByLayer[agrLayer - 2][0]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                            pattType |= pattMask02;
                        else
                            pattType |= pattMask04;
                    }
                    if(condsByLayer[agrLayer - 2].size() > 1)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 2][1]]))
                        {
                            if(pattType & pattMask03)
                                return -1;
                            pattType |= pattMask03;
                        }
                        else if(conds[condsByLayer[agrLayer - 2][1]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask02)
                                pattType |= pattMask01;
                            else
                                pattType |= pattMask02;
                        }
                        else
                        {
                            if(pattType & pattMask04)
                                pattType |= pattMask05;
                            else
                                pattType |= pattMask04;
                        }
                    }
                    if(condsByLayer[agrLayer - 2].size() > 2)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 2][2]]))
                        {
                            if(pattType & pattMask03)
                                return -1;
                            pattType |= pattMask03;
                        }
                        else if(conds[condsByLayer[agrLayer - 2][2]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask02)
                            {
                                if(pattType & pattMask01)
                                    return -1;
                                pattType |= pattMask01;
                            }
                            else
                                pattType |= pattMask02;
                        }
                        else
                        {
                            if(pattType & pattMask04)
                            {
                                if(pattType & pattMask05)
                                    return -1;
                                pattType |= pattMask05;
                            }
                            else
                                pattType |= pattMask04;
                        }
                    }
                    if(condsByLayer[agrLayer - 2].size() > 3)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 2][3]]))
                        {
                            if(pattType & pattMask03)
                                return -1;
                            pattType |= pattMask03;
                        }
                        else if(conds[condsByLayer[agrLayer - 2][3]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask02)
                            {
                                if(pattType & pattMask01)
                                    return -1;
                                pattType |= pattMask01;
                            }
                            else
                                pattType |= pattMask02;
                        }
                        else
                        {
                            if(pattType & pattMask04)
                            {
                                if(pattType & pattMask05)
                                    return -1;
                                pattType |= pattMask05;
                            }
                            else
                                pattType |= pattMask04;
                        }
                    }
                    if(condsByLayer[agrLayer - 2].size() > 4)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer - 2][4]]))
                        {
                            if(pattType & pattMask03)
                                return -1;
                            pattType |= pattMask03;
                        }
                        else if(conds[condsByLayer[agrLayer - 2][4]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask02)
                            {
                                if(pattType & pattMask01)
                                    return -1;
                                pattType |= pattMask01;
                            }
                            else
                                pattType |= pattMask02;
                        }
                        else
                        {
                            if(pattType & pattMask04)
                            {
                                if(pattType & pattMask05)
                                    return -1;
                                pattType |= pattMask05;
                            }
                            else
                                pattType |= pattMask04;
                        }
                    }
                    if(condsByLayer[agrLayer - 2].size() > 5)
                    {
                        return -1;
                    }
                }
                if(const auto& f = condsByLayer.find(agrLayer + 1); f != condsByLayer.end())
                {
                    if(condsByLayer[agrLayer + 1].size() > 0)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 1][0]]))
                            pattType |= pattMask17;
                        else if(conds[condsByLayer[agrLayer + 1][0]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                            pattType |= pattMask16;
                        else
                            pattType |= pattMask18;
                    }
                    if(condsByLayer[agrLayer + 1].size() > 1)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 1][1]]))
                        {
                            if(pattType & pattMask17)
                                return -1;
                            pattType |= pattMask17;
                        }
                        else if(conds[condsByLayer[agrLayer + 1][1]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask16)
                                pattType |= pattMask15;
                            else
                                pattType |= pattMask16;
                        }
                        else
                        {
                            if(pattType & pattMask18)
                                pattType |= pattMask19;
                            else
                                pattType |= pattMask18;
                        }
                    }
                    if(condsByLayer[agrLayer + 1].size() > 2)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 1][2]]))
                        {
                            if(pattType & pattMask17)
                                return -1;
                            pattType |= pattMask17;
                        }
                        else if(conds[condsByLayer[agrLayer + 1][2]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask16)
                            {
                                if(pattType & pattMask15)
                                    return -1;
                                pattType |= pattMask15;
                            }
                            else
                                pattType |= pattMask16;
                        }
                        else
                        {
                            if(pattType & pattMask18)
                            {
                                if(pattType & pattMask19)
                                    return -1;
                                pattType |= pattMask19;
                            }
                            else
                                pattType |= pattMask18;
                        }
                    }
                    if(condsByLayer[agrLayer + 1].size() > 3)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 1][3]]))
                        {
                            if(pattType & pattMask17)
                                return -1;
                            pattType |= pattMask17;
                        }
                        else if(conds[condsByLayer[agrLayer + 1][3]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask16)
                            {
                                if(pattType & pattMask15)
                                    return -1;
                                pattType |= pattMask15;
                            }
                            else
                                pattType |= pattMask16;
                        }
                        else
                        {
                            if(pattType & pattMask18)
                            {
                                if(pattType & pattMask19)
                                    return -1;
                                pattType |= pattMask19;
                            }
                            else
                                pattType |= pattMask18;
                        }
                    }
                    if(condsByLayer[agrLayer + 1].size() > 4)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 1][4]]))
                        {
                            if(pattType & pattMask17)
                                return -1;
                            pattType |= pattMask17;
                        }
                        else if(conds[condsByLayer[agrLayer + 1][4]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask16)
                            {
                                if(pattType & pattMask15)
                                    return -1;
                                pattType |= pattMask15;
                            }
                            else
                                pattType |= pattMask16;
                        }
                        else
                        {
                            if(pattType & pattMask18)
                            {
                                if(pattType & pattMask19)
                                    return -1;
                                pattType |= pattMask19;
                            }
                            else
                                pattType |= pattMask18;
                        }
                    }
                    if(condsByLayer[agrLayer + 1].size() > 5)
                    {
                        return -1;
                    }
                }
                if(const auto& f = condsByLayer.find(agrLayer + 2); f != condsByLayer.end())
                {
                    if(condsByLayer[agrLayer + 2].size() > 0)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 2][0]]))
                            pattType |= pattMask22;
                        else if(conds[condsByLayer[agrLayer + 2][0]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                            pattType |= pattMask21;
                        else
                            pattType |= pattMask23;
                    }
                    if(condsByLayer[agrLayer + 2].size() > 1)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 2][1]]))
                        {
                            if(pattType & pattMask22)
                                return -1;
                            pattType |= pattMask22;
                        }
                        else if(conds[condsByLayer[agrLayer + 2][1]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask21)
                                pattType |= pattMask20;
                            else
                                pattType |= pattMask21;
                        }
                        else
                        {
                            if(pattType & pattMask23)
                                pattType |= pattMask24;
                            else
                                pattType |= pattMask23;
                        }
                    }
                    if(condsByLayer[agrLayer + 2].size() > 2)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 2][2]]))
                        {
                            if(pattType & pattMask22)
                                return -1;
                            pattType |= pattMask22;
                        }
                        else if(conds[condsByLayer[agrLayer + 2][2]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask21)
                            {
                                if(pattType & pattMask20)
                                    return -1;
                                pattType |= pattMask20;
                            }
                            else
                                pattType |= pattMask21;
                        }
                        else
                        {
                            if(pattType & pattMask23)
                            {
                                if(pattType & pattMask24)
                                    return -1;
                                pattType |= pattMask24;
                            }
                            else
                                pattType |= pattMask23;
                        }
                    }
                    if(condsByLayer[agrLayer + 2].size() > 3)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 2][3]]))
                        {
                            if(pattType & pattMask22)
                                return -1;
                            pattType |= pattMask22;
                        }
                        else if(conds[condsByLayer[agrLayer + 2][3]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask21)
                            {
                                if(pattType & pattMask20)
                                    return -1;
                                pattType |= pattMask20;
                            }
                            else
                                pattType |= pattMask21;
                        }
                        else
                        {
                            if(pattType & pattMask23)
                            {
                                if(pattType & pattMask24)
                                    return -1;
                                pattType |= pattMask24;
                            }
                            else
                                pattType |= pattMask23;
                        }
                    }
                    if(condsByLayer[agrLayer + 2].size() > 4)
                    {
                        if(conds[condsByLayer[agrLayer][agrIdx]].proj_intersect(conds[condsByLayer[agrLayer + 2][4]]))
                        {
                            if(pattType & pattMask22)
                                return -1;
                            pattType |= pattMask22;
                        }
                        else if(conds[condsByLayer[agrLayer + 2][4]].right() < conds[condsByLayer[agrLayer][agrIdx]].left())
                        {
                            if(pattType & pattMask21)
                            {
                                if(pattType & pattMask20)
                                    return -1;
                                pattType |= pattMask20;
                            }
                            else
                                pattType |= pattMask21;
                        }
                        else
                        {
                            if(pattType & pattMask23)
                            {
                                if(pattType & pattMask24)
                                    return -1;
                                pattType |= pattMask24;
                            }
                            else
                                pattType |= pattMask23;
                        }
                    }
                    if(condsByLayer[agrLayer + 2].size() > 5)
                    {
                        return -1;
                    }
                }
            // }


        }
    }


    return pattType;
}
#endif  // COMMENTED OUT: Used only in split_vertical_pattern

#if 0  // COMMENTED OUT: Used only in scanAll_old
void DesignGeometry :: split_vertical_pattern(std::map<int, MetalProfile>& lmp,
                                              int                          ccln,
                                              int                          condNum,
                                              LGConductor *                agrCond,
                                              int                          low_agr,
                                              int                          up_agr,
                                              int                          patCenter,
                                              int                          low,
                                              int                          up,
                                              bool                         isX,
                                              int                          coord,
                                              int                          delta,
                                              bool                         computeC,
                                              std::vector<double> *        parallelRes,
                                              int                          partNum)
{
    ++patCnt;
    int layerNum = ccln;
    int widthAgr = up_agr - low_agr;
    int width = 0;
    double scaling = static_cast<double>(def->get_dbu());
    int minSpacing = INT_MAX;
    std::map<int, LGConductor *> condsIdx;
    int idx = 1;

    const TNet * agrNet  = agrCond->net;
    ConductorConf2D cc2d;
    cc2d.set_agressor_net_num(idx);
    drawn_conductor_piece2d dca((low_agr - patCenter + widthAgr / 2) / scaling,
                               widthAgr / scaling,
                               idx,
                               layerNum);
    cc2d.add_drawn_conductor_piece(dca);
    condsIdx[idx] = agrCond;
    int agrNetIdx = idx;

    for(std::map<int, MetalProfile>::iterator it_lay=lmp.begin(); it_lay!=lmp.end(); ++it_lay)
    {
        layerNum = it_lay->first;
        MetalProfile& mp = it_lay->second;
        for(MetalProfile::Iterator it_mp(mp.begin()); it_mp!=mp.end(); ++it_mp)
        {
            int low_mp = (*it_mp)->lowCom;
            int up_mp  = (*it_mp)->upCom;
            if(low_mp > up || up_mp < low) // отбрасываем те, что вне хало
                continue;

            // обрезаем те, что выходят за предел хало
            if(up_mp > up)
                up_mp = up;
            if(low_mp < low)
                low_mp = low;

            width = up_mp - low_mp;
            LGConductor* c = (*it_mp)->c;
            if(!c || c == agrCond || width == 0)
                continue;

            ++idx;
            drawn_conductor_piece2d dc((low_mp - patCenter + width / 2) / scaling,
                                       width / scaling,
                                       idx,
                                       layerNum);
            cc2d.add_drawn_conductor_piece(dc);
            condsIdx[idx] = c;

            // Spacing for resistance by width and spacing
            if(layerNum == ccln)
            {
                int spacing = low_agr - (low_mp + width);
                if(spacing > 0 && spacing < minSpacing)
                {
                    minSpacing = spacing;
                }
                else
                {
                    spacing = low_mp - (low_agr + widthAgr);
                    if(spacing > 0 && spacing < minSpacing)
                    {
                        minSpacing = spacing;
                    }
                }
            }
        }
    }

#ifdef EXT_DEBUG_FILES // Сохраняем паттерн для отладки
    save_vertical_pattern_to_xml(cc2d, isX, coord, patCenter, ccln, condNum, partNum);
    save_vertical_pattern_to_gnuplot(cc2d, isX, coord, patCenter, ccln, condNum, partNum);
#endif

    static const auto useTechfile = getenv("USE_TECHFILE");
    int pattType = -1;
    if(useTechfile)
    {
        pattType = getTypeOfPattern(cc2d);
        if(pattType != -1)
        {
            DBG_PRINTF("pvr split_vertical_pattern: pattern found - pattType=%i\n", pattType);
        }
        else
        {
            DBG_PRINTF("pvr split_vertical_pattern: pattern not found - pattType=%i\n", pattType);
        }
    }

    double dLength = delta / scaling;
    calculate_resistance(dLength, agrCond, isX, minSpacing, parallelRes, widthAgr);

    if(computeC && compute_c_flag[agrNet->id_])
    {
        // Вычисляем ёмкости
        BemFieldSolver2d bem;
        std::map< std::pair<int,int>, double > ntl;
        const double tolerance = 0.05;
        size_t segCnt = segments.size();
        size_t sz = segCnt * 2 + 1; // gnd or 0 is adding one
        if(!cc)
        {
            cc = new ComputedCaps;
            size_t cap_sz = sz * (sz + 1);
            //std :: cerr << "Size in Gigs = " << double(sizeof(double) * cap_sz ) / (1 << 30) << std :: endl;
            //cc->result_caps.resize(cap_sz);
            //for(size_t i = 0; i < cap_sz; ++i)
            //    cc->result_caps[i] = .0;
        }

        if(useTechfile && (!(pattType ^ (1 << 17)) || !(pattType ^ (1 << 22))
                        || !(pattType ^ (1 << 16)) || !(pattType ^ (1 << 18))
                        || !(pattType ^ (1 << 21)) || !(pattType ^ (1 << 23))))
        {
            DBG_PRINTF("pvr split_vertical_pattern: generalyzed stack pattern - pattType=%i\n", pattType);
            P2Dext2p p2d;
            double cc;
            double cg;
            p2d.genstackpat(ccln,
                            cc2d.get_drawn_conductor_piece(1).metal_num,
                            cc2d.get_ground_plane_metnum(),
                            cc2d.get_top_plane_metnum(),
                            dca.width,
                            cc2d.get_drawn_conductor_piece(1).pos,
                            cc2d.get_drawn_conductor_piece(1).width,
                            prc,
                            cc,
                            cg,
                            useTechfile);
            DBG_PRINTF("pvr split_vertical_pattern: generalyzed stack pattern: cc=%g cg=%g\n", cc, cg);
        }
#if(0)
        else if(   !(pattType ^ (1 << 11 & 1 << 12))
                || !(pattType ^ (1 << 12 & 1 << 13))
                || !(pattType ^ (1 << 13 & 1 << 14)))
        {
            DBG_PRINTF("pvr split_vertical_pattern: 3 wires pattern - pattType=%i\n", pattType);
            cc2d.sort_conductors();
            drawn_conductor_piece2d cl = cc2d.get_drawn_conductor_piece(0);
            drawn_conductor_piece2d ca = cc2d.get_drawn_conductor_piece(1);
            drawn_conductor_piece2d cr = cc2d.get_drawn_conductor_piece(2);
            double lcc, rcc;
            double cg;
            P2Dext2p p2d;
            p2d.pat3wires(ccln, cc2d.get_ground_plane_metnum(), cc2d.get_top_plane_metnum(),
                          ca.width,
                          cl.pos, cl.width, std::abs(cl.pos) - cl.width/2 - ca.width/2, true,
                          cr.pos, cr.width, cr.pos - cl.width/2 - ca.width/2, true,
                          prc,
                          lcc, rcc, cg);
            DBG_PRINTF("pvr split_vertical_pattern: 3 wires pattern: lcc=%g rcc=%g cg=%g\n", lcc, rcc, cg);
        }
#endif
        else if(bem.BEM2DExtractor(cc2d, prc, agrNetIdx, ntl, tolerance))
        {
            double cap = .0;

            // пишем результат матрицу ёмкостей
            DBG_PRINTF("pvr split_vertical_pattern: other pattern - pattType=%i\n", pattType);
            for (std::map< std::pair<int,int>, double >::iterator it=ntl.begin(); it!=ntl.end(); ++it)
            {
                int port1 = 0;
                int net1 = 0;
                int seg1 = 0;
                LGPinConnection * con1 = 0;
                if(it->first.first != 0)
                {
                    net1 = condsIdx[it->first.first]->net->id_;
                    seg1 = condsIdx[it->first.first]->segment_num;

                    if(seg1 < 0)
                        continue;

                    if(condsIdx[it->first.first]->connections[0].is_port()
                        && condsIdx[it->first.first]->connections[0].port_connection == segments[seg1 - 1].con2
                        && !condsIdx[it->first.first]->connections[0].port_connection->cIsSet)
                    {
                        con1 = segments[seg1 - 1].con2;
                        port1 = segCnt;
                        con1->cIsSet = true;
                    }
                    else if(condsIdx[it->first.first]->connections[1].is_port()
                        && condsIdx[it->first.first]->connections[1].port_connection == segments[seg1 - 1].con2
                        && !condsIdx[it->first.first]->connections[1].port_connection->cIsSet)
                    {
                        con1 = segments[seg1 - 1].con2;
                        port1 = segCnt;
                        con1->cIsSet = true;
                    }
                    else
                    {
                        con1 = segments[seg1 - 1].con1;
                    }
                }
                int port2 = 0;
                int net2 = 0;
                int seg2 = 0;
                LGPinConnection * con2 = 0;
                if(it->first.second != 0)
                {
                    net2 = condsIdx[it->first.second]->net->id_;
                    seg2 = condsIdx[it->first.second]->segment_num;

                    if(seg2 < 0)
                        continue;

                    if(condsIdx[it->first.second]->connections[0].is_port()
                        && condsIdx[it->first.second]->connections[0].port_connection == segments[seg2 - 1].con2
                        && !condsIdx[it->first.second]->connections[0].port_connection->cIsSet)
                    {
                        con2 = segments[seg2 - 1].con2;
                        port2 = segCnt;
                        con2->cIsSet = true;
                    }
                    else if(condsIdx[it->first.second]->connections[1].is_port()
                        && condsIdx[it->first.second]->connections[1].port_connection == segments[seg2 - 1].con2
                        && !condsIdx[it->first.second]->connections[1].port_connection->cIsSet)
                    {
                        con2 = segments[seg2 - 1].con2;
                        port2 = segCnt;
                        con2->cIsSet = true;
                    }
                    else
                    {
                        con2 = segments[seg2 - 1].con1;
                    }
                }

                if(net1 == net2)
                    continue;

                cap = it->second * dLength;
                size_t idx = (seg2 + port2) * ( sz + 1 ) + (seg1 + port1);
                //cc->result_caps[idx] += cap;
                cc->result_caps_map[std::make_pair(seg2 + port2, seg1 + port1)] += cap;
                size_t idx_total = (seg2 + port2) * ( sz + 1 ) + (seg2 + port2);
                //cc->result_caps[idx_total] += cap;
                //cc->result_caps_map[std::make_pair(seg2 + port2, seg2 + port2)] += cap;
            }
        }
        else
        {
            printf("info: ёмкости не найдены (паттерн %u, цепь %s)\n", patCnt, agrNet->name_.c_str());fflush(stdout);
        }
    }
}
#endif  // COMMENTED OUT: Used only in scanAll_old

#if 0  // COMMENTED OUT: Used only in scanAll_old
void DesignGeometry :: construct_vertical_pattern3(std::map<int, MetalProfile>& lmp,
                                                   int                          ccln,
                                                   bool                         isX,
                                                   int                          coord,
                                                   int                          delta,
                                                   bool                         computeC)
{
    LGConductor * agrCond = nullptr;
    const TNet *  agrNet  = nullptr;

    // halo for current layer
    const  conductor_layer * cl = prc->get_conductor(ccln);
    if(!cl)
        return;
    double coeff                = 5.0;
    double maxHalo              = 10.0;
    double min_width   = cl->get_min_width();
    double min_spacing = cl->get_min_spacing();
    double haloD = std::min(coeff * (min_width + min_spacing), maxHalo);
    int    halo  = static_cast<int>(static_cast<double>(def->get_dbu()) * haloD + .5);

    MetalProfile& mp = lmp[ccln];
    int condNum = 0;
    // проходим по всем проводникам слоя и делаем каждый агрессивным по очереди
    for(MetalProfile::Iterator it(mp.begin()); it!=mp.end(); ++it)
    {
        ++condNum;
        agrCond = (*it)->c;

        //calculate_resistance(delta, agrCond, isX);

        int agrWidth = (*it)->upCom - (*it)->lowCom;

        // границы паттерна
        int low = (*it)->lowCom - halo + agrWidth / 2;
        int up  = (*it)->upCom  + halo - agrWidth / 2;

        if(agrWidth > (2 * halo)) // split pattern if agressive conductor is wider then 2 halo
        {
            bool notEnd = true;
            low = (*it)->lowCom - halo;
            up  = (*it)->lowCom + halo;
            int low_agr = (*it)->lowCom;
            int up_agr  = up;
            int patCenter = (*it)->lowCom;
            int partNum = 0;
            std::vector<double> parallelRes;
            DBG_PRINTF("pvr construct_vertical_pattern3: agrWidth=%d halo=%d\n", agrWidth, halo);
            while(notEnd)
            {
                ++partNum;
                split_vertical_pattern(lmp,
                                       ccln,
                                       condNum,
                                       agrCond,
                                       low_agr,
                                       up_agr,
                                       patCenter,
                                       low,
                                       up,
                                       isX,
                                       coord,
                                       delta,
                                       computeC,
                                       &parallelRes,
                                       partNum);

                low = up;
                up  = low + 2 * halo;
                low_agr = low;
                up_agr  = ((*it)->upCom > up) ? up : (*it)->upCom;
                patCenter = low + halo;
                if((*it)->upCom < low)
                    notEnd = false;
            }

            DBG_PRINTF("pvr construct_vertical_pattern3: parallelRes.size=%lu\n", parallelRes.size());
            if(!parallelRes.empty())
            {
                double R1 = parallelRes.back();
                parallelRes.pop_back();
                while(!parallelRes.empty())
                {
                    double R2 = parallelRes.back();
                    parallelRes.pop_back();
                    R1 = R1 * R2 / (R1 + R2);
                }
                agrCond->resistanceIncr += R1;
            }
        }
        else
        {
            int patCenter = (*it)->lowCom + agrWidth / 2; // центр паттерна
            split_vertical_pattern(lmp,
                                   ccln,
                                   condNum,
                                   agrCond,
                                   (*it)->lowCom,
                                   (*it)->upCom,
                                   patCenter,
                                   low,
                                   up,
                                   isX,
                                   coord,
                                   delta,
                                   computeC);
        }
    }
}
#endif  // COMMENTED OUT: Used only in scanAll_old

#if 0  // COMMENTED OUT: Used only in scan2
bool DesignGeometry :: getWiresAndViasInBoundary(std::vector<LGWire*>& design_wires_inBoundary,
                                                 std::vector<LGVia*>& design_vias_inBoundary)
{
    int y_min = wireBoundary.bottom - halo;
    int y_max = wireBoundary.top + halo;
    int x_min = wireBoundary.left - halo;
    int x_max = wireBoundary.right + halo;

    for(auto & c : get_design_wires())
    {
        LGWire* w = c;
        TRecti r(w->get_rect());
        if(r.left > x_max || r.right < x_min || r.top < y_min || r.bottom > y_max)
        {
            // out of aggressive net boundary
            continue;
        }
        design_wires_inBoundary.push_back(w);
    }
    for(auto & c : get_design_vias())
    {
        LGVia* v = c;
        TRecti r(v->get_rect());
        if(r.left > x_max || r.right < x_min || r.top < y_min || r.bottom > y_max)
        {
            // out of aggressive net boundary
            continue;
        }
        design_vias_inBoundary.push_back(v);
    }

    return true;
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Used only in scan2
bool DesignGeometry :: not_in_halo(int  lower,
                                   int  upper,
                                   int  layer_num,
                                   std::list<std::pair<TRecti, LGConductor*>> & agrConductors,
                                   bool isX)
{
    for(auto & c : agrConductors)
    {
        if(c.second)
        {
            int low = (isX ? c.first.bottom : c.first.left)  - c.second->halo;
            int up  = (isX ? c.first.top    : c.first.right) + c.second->halo;
            if((lower > low && lower < up) || (upper > low && upper < up))
                if(layer_num >= c.second->lower_layer && layer_num <= c.second->upper_layer)
                    return false;
        }
    }
    return true;
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Used only in scan2
void DesignGeometry::addViaConductorsToProfileMap(std::map<int, MetalProfile>&  lmp,
                                                  const process*                prc,
                                                  LGVia*                        v,
                                                  int                           low,
                                                  int                           up)
{
    for(int i = 0; i < v->via->layers().size(); i++)
    {
        const TVia::Layer& l = v->via->layers()[i];
        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
        if(layer_num != -1) // только металлы!
        {
            addConductorToProfileMap(lmp, layer_num, v, low, up);
        }
    }
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Used only in scan2
void DesignGeometry::removeViaConductorsFromProfileMap(std::map<int, MetalProfile>&  lmp,
                                       const process*                prc,
                                       LGVia*                        v)
{
    for(int i = 0; i < v->via->layers().size(); i++)
    {
        const TVia::Layer& l = v->via->layers()[i];
        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
        if(layer_num != -1) // только металлы!
        {
            if(auto f = lmp.find(layer_num); f!=lmp.end())
            {
                f->second.erase(v);
            }
        }
    }
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Used only in scan2
bool DesignGeometry :: findCondRectAndAdd(std::list<std::pair<TRecti, LGConductor*>>& condRects,
                                          LGConductor* c,
                                          int coord,
                                          bool isX)
{
    for(const auto& cr : condRects)
    {
        if(cr.second == c)
        {
            if(c->is_wire())
            {
                return true;
            }
            else if(c->is_via())
            {
                LGVia * v = dynamic_cast<LGVia*>(c);
                if(v && v->via)
                {
                    bool match = false;
                    for(const TVia::Layer& l: v->via->layers())
                    {
                        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                        if(layer_num != -1)
                        {
                            TRecti r(v->get_rect(l.layer()->number()));
                            if(isX ? r.left == coord : r.bottom == coord)
                                if(r == cr.first)
                                    return true;
                        }
                    }
                }
            }
        }
    }
    if(c->is_wire())
    {
        condRects.push_back(std::make_pair(c->get_rect(), c));
        return false;
    }
    else if(c->is_via())
    {
        LGVia * v = dynamic_cast<LGVia*>(c);
        if(v && v->via)
        {
            for(const TVia::Layer& l: v->via->layers())
            {
                int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                if(layer_num != -1)
                {
                    TRecti r(v->get_rect(l.layer()->number()));
                    if(isX ? r.left == coord : r.bottom == coord)
                    {
                        condRects.push_back(std::make_pair(r, c));
                        return false;
                    }
                }
            }
        }
    }
    return true;
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Used only in scan2
bool DesignGeometry :: findCondRectAndDelete(std::list<std::pair<TRecti, LGConductor*>>& condRects,
                                             LGConductor* c,
                                             int coord,
                                             bool isX)
{
    for(std::list<std::pair<TRecti, LGConductor*>>::iterator it = condRects.begin();
         it != condRects.end(); ++it)
    {
        if(it->second == c)
        {
            if(c->is_wire())
            {
                condRects.erase(it);
                return true;
            }
            else if(c->is_via())
            {
                LGVia * v = dynamic_cast<LGVia*>(c);
                if(v && v->via)
                {
                    bool match = false;
                    for(const TVia::Layer& l: v->via->layers())
                    {
                        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                        if(layer_num != -1)
                        {
                            TRecti r(v->get_rect(l.layer()->number()));
                            if(isX ? r.left == coord : r.bottom == coord)
                            {
                                if(r == it->first)
                                {
                                    condRects.erase(it);
                                    return true;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    return false;
}
#endif  // COMMENTED OUT: Used only in scan2

#if 0  // COMMENTED OUT: Old implementation
bool DesignGeometry :: scan2(std::vector<TNet*> net, bool computeC)
{
    DBG_PRINTF("start - %f\n", getTime());
    if(net.empty())
    {
        std::cerr << "Warning: no net selected. Please select net." << std::endl;
        return false;
    }

    std::map<int, MetalProfile> lmp; // статус сканлайна: номер слоя металла - профиль в этом слое
    std::map<int, MetalProfile> lmp_prev;
    //std::unordered_set<LGConductor*> agr_nets_conductors; // агрессивные цепи в текущем сечении
    std::list<std::pair<TRecti, LGConductor*>> agrConductors;
    std::list<std::pair<TRecti, LGConductor*>> agrConductors_prev;
    std::vector<LGWire*> design_wires_inBoundary;
    std::vector<LGVia*>  design_vias_inBoundary;

    bool onlyInBoundary = true;
    if(onlyInBoundary)
    {
        getWiresAndViasInBoundary(design_wires_inBoundary, design_vias_inBoundary);
    }
    else
    {
        design_wires_inBoundary = get_design_wires();
        design_vias_inBoundary  = get_design_vias();
    }

    std::vector<LGWire*> design_wires_l = design_wires_inBoundary;
    std::vector<LGVia*> design_vias_l = design_vias_inBoundary;
    std::vector<LGWire*> design_wires_l_cur = design_wires_l;
    std::vector<LGVia*> design_vias_l_cur = design_vias_l;

    auto cmpX = [](std::pair<TRecti, LGConductor*> left, std::pair<TRecti, LGConductor*> right)
    {
        return (left.first.right) > (right.first.right);
    };
    std::priority_queue<std::pair<TRecti, LGConductor*>, std::vector<std::pair<TRecti, LGConductor*>>, decltype(cmpX)> pqX(cmpX);

    auto cmpY = [](std::pair<TRecti, LGConductor*> bottom, std::pair<TRecti, LGConductor*> top)
    {
        return (bottom.first.top) > (top.first.top);
    };
    std::priority_queue<std::pair<TRecti, LGConductor*>, std::vector<std::pair<TRecti, LGConductor*>>, decltype(cmpY)> pqY(cmpY);

    int last_coord = INT_MIN; // to find where is our global value for design
    unsigned long ulHash = 0;
    unsigned long ulHashLast = 0;
    bool not_first_line = false;
    int layerNum = -1;
    size_t ecnt = 0;
    int x = wireBoundary.left;
    int y = wireBoundary.bottom;
    int dx = 0;
    int dy = 0;
    bool isX = true;
    //printf("start - %f\n", getTime());fflush(stdout);

    // --------------------   scan along x   --------------------

    std::map<int, std::set<int>>::iterator it = all_geometry_x_.begin();
    for(; it != all_geometry_x_.end(); ++it)
    {
        if(it->first >= wireBoundary.left)
            break;
    }

    for(; it != all_geometry_x_.end(); ++it)
    {
        x = it->first;
        if(x >= wireBoundary.right)
            break;
        // проверяем и убираем прямоугольники, если мы достигли их правого края
        if(!pqX.empty())
        {
            if(pqX.top().first.right == x)
            {
                for (; pqX.top().first.right == x && !pqX.empty(); pqX.pop())
                {
                    if(pqX.top().second->is_wire())
                    {
                        LGWire* w = dynamic_cast<LGWire*>(pqX.top().second);
                        if(w)
                        {
                            getHash(ulHash,
                                    w->layer->number(),
                                    w->get_rect().bottom,
                                    w->get_rect().top);
                            if(w->net->name_ == net[0]->name_)
                            {
                                findCondRectAndDelete(agrConductors, w, x, isX);
                            }
                            if(auto f = lmp.find(techHelper_.conductorLayerIndex(w->layer->name())); f!=lmp.end())
                            {
                                f->second.erase(w);
                            }
                        }
                    }
                    else if(pqX.top().second->is_via())
                    {
                        LGVia * v = dynamic_cast<LGVia*>(pqX.top().second);
                        if(v && v->via)
                        {
                            for(const TVia::Layer& l: v->via->layers())
                            {
                                int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                                if(layer_num != -1)
                                {
                                    if(l.layer()->number() != -1)
                                    {
                                        TRecti r(v->get_rect(l.layer()->number()));
                                        if(r.right == x)
                                        {
                                            getHash(ulHash,
                                                    l.layer()->number(),
                                                    pqX.top().first.bottom,
                                                    pqX.top().first.top);
                                            if(v->net->name_ == net[0]->name_)
                                            {
                                                findCondRectAndDelete(agrConductors, v, x, isX);
                                            }
                                            if(auto f = lmp.find(layer_num); f!=lmp.end())
                                                f->second.erase(v);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } // !pqX.empty()

        if(not_first_line)
        {
            auto cx = design_conductors_x.find(x);
            if(cx != design_conductors_x.end())
            {
               // std::stable_sort(cx->second.begin(), cx->second.end(), compareBottom);

                // сперва ищем новые агрессивные цепи
                for(auto & c : cx->second)
                {
                    if(c.cond->net->name_ == net[0]->name_)
                    {
                        findCondRectAndAdd(agrConductors, c.cond, x, isX);
                    }
                }

                // добавляем в статус всё что попало в хало
                for(auto & c : cx->second)
                {
                    if(c.cond->is_wire())
                    {
                        LGWire* w = static_cast<LGWire*>(c.cond);
                        TRecti r(w->get_rect());

                        int layer_num = techHelper_.conductorLayerIndex(w->layer->name());
                        if(not_in_halo(r.bottom, r.top, layer_num, agrConductors, isX))
                        {
                            continue;
                        }

                        addConductorToProfileMap(lmp, layer_num, w, r.bottom, r.top);
                        pqX.push(std::make_pair(r, w));
                        getHash(ulHash, w->layer->number(), r.bottom, r.top);
                    }
                    else if(c.cond->is_via())
                    {
                        LGVia * v = static_cast<LGVia*>(c.cond);
                        if(v && v->via)
                        {
                            for(const TVia::Layer& l: v->via->layers())
                            {
                                int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                                if(layer_num != -1)
                                {
                                    if(l.layer()->number() != -1)
                                    {
                                        TRecti rl(v->get_rect(l.layer()->number()));
                                        if(!not_in_halo(rl.bottom, rl.top, layer_num, agrConductors, isX))
                                        {
                                            if(rl.left == x)
                                            {
                                                pqX.push(std::make_pair(rl, v));
                                                addConductorToProfileMap(lmp, layer_num, v, rl.bottom, rl.top);
                                                getHash(ulHash,
                                                        l.layer()->number(),
                                                        rl.bottom,
                                                        rl.top);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        else // first line
        {

            // находим текущий аггрессивный проводник(и).
            for(auto & c : design_wires_l_cur)
            {
                LGWire* w = c;
                TRecti r(w->get_rect());
                if((r.left == x || (r.left < x && r.right > x))
                    && w && w->net->name_ == net[0]->name_)
                {
                    findCondRectAndAdd(agrConductors, c, x, isX);
                }
            }
            // также находим текущий аггрессивный проводник(и) среди via.
            for(auto & c : design_vias_l_cur)
            {
                LGVia * v = c;
                if(v && v->via && v->net && v->net->name_ == net[0]->name_)
                {
                    for(const TVia::Layer& l: v->via->layers())
                    {
                        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                        if(layer_num != -1)
                        {
                            if(l.layer()->number() != -1)
                            {
                                TRecti r(v->get_rect(l.layer()->number()));
                                if(r.left == x || (r.left < x && r.right > x))
                                {
                                    findCondRectAndAdd(agrConductors, c, x, isX);
                                }
                            }
                        }
                    }
                }
            }

            // поиск среди всех LGWire
            while(!design_wires_l_cur.empty())
            {
                LGWire* w = dynamic_cast<LGWire*>(design_wires_l_cur.back());
                design_wires_l_cur.pop_back();

                TRecti r(w->get_rect());

                int layer_num = techHelper_.conductorLayerIndex(w->layer->name());
                if(layer_num == -1
                    || not_in_halo(r.bottom, r.top, layer_num, agrConductors, isX))
                {
                    continue;
                }

                if(r.left == x || (r.left < x && r.right > x))
                {
                    // begining edge of conductor, add to current state
                    addConductorToProfileMap(lmp, layer_num, w, r.bottom, r.top);
                    pqX.push(std::make_pair(r, w));
                    getHash(ulHash, w->layer->number(), r.bottom, r.top);
                }
            }

            // поиск среди всех LGVia
            while(!design_vias_l_cur.empty())
            {
                LGVia * v = dynamic_cast<LGVia*>(design_vias_l_cur.back());
                design_vias_l_cur.pop_back();

                if(v && v->via)
                {
                    for(const TVia::Layer& l: v->via->layers())
                    {
                        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                        if(layer_num != -1) // only metalls
                        {
                            TRecti r(v->get_rect(l.layer()->number()));
                            if(not_in_halo(r.bottom, r.top, layer_num, agrConductors, isX))
                            {
                                continue;
                            }
                            // добавляем если мы в начале прямоугольника или в середине
                            if(r.left == x || (r.left < x && r.right > x))
                            {
                                addConductorToProfileMap(lmp, layer_num, v, r.bottom, r.top);
                                pqX.push(std::make_pair(r, v));
                                getHash(ulHash,
                                        l.layer()->number(),
                                        r.bottom,
                                        r.top);
                            }
                        }
                    }
                }
            }
        } // end first line

        // проверяем, изменился ли вертикальный паттерн
        if(ulHash != ulHashLast)
        {
            ulHashLast = ulHash;
            // vertical pattern is changed, calculate capacitance
            if(not_first_line)
            {
                dx = x - last_coord;
                construct_vertical_pattern2(lmp_prev, agrConductors_prev, net[0], isX, dx, last_coord, computeC);
            }
            lmp_prev = lmp;
            agrConductors_prev = agrConductors;
            last_coord = x;
        }

        not_first_line = true;
    }
    DBG_PRINTF("stop x - %f\n", getTime());


    // reset scanline state
    for(auto & l : lmp)
        l.second.clear();
    lmp.clear();
    agrConductors.clear();
    design_wires_l = design_wires_inBoundary;
    design_vias_l = design_vias_inBoundary;
    design_wires_l_cur = design_wires_l;
    design_vias_l_cur = design_vias_l;
    last_coord = INT_MIN; // to find where is our global value for design
    ulHash = 0;
    ulHashLast = 0;
    not_first_line = false;

    // --------------------   scan along y   --------------------
    isX = false;
    it = all_geometry_y_.begin();
    for(; it != all_geometry_y_.end(); ++it)
    {
        if(it->first >= wireBoundary.bottom)
            break;
    }

    for(; it != all_geometry_y_.end(); ++it)
    {
        y = it->first;
        if(y >= wireBoundary.top)
            break;

        // проверяем и убираем прямоугольники, если мы достигли их верхнего края
        if(!pqY.empty())
        {
            if(pqY.top().first.top == y)
            {
                for (; pqY.top().first.top == y && !pqY.empty(); pqY.pop())
                {
                    if(pqY.top().second->is_wire())
                    {
                        LGWire* w = dynamic_cast<LGWire*>(pqY.top().second);
                        if(w)
                        {
                            getHash(ulHash,
                                    w->layer->number(),
                                    w->get_rect().left,
                                    w->get_rect().right);
                            if(w->net->name_ == net[0]->name_)
                            {
                                findCondRectAndDelete(agrConductors, w, y, isX);
                            }
                            if(auto f = lmp.find(techHelper_.conductorLayerIndex(w->layer->name())); f!=lmp.end())
                                f->second.erase(w);
                        }
                    }
                    else if(pqY.top().second->is_via())
                    {
                        LGVia * v = dynamic_cast<LGVia*>(pqY.top().second);
                        if(v && v->via)
                        {
                            for(const TVia::Layer& l: v->via->layers())
                            {
                                int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                                if(layer_num != -1)
                                {
                                    TRecti r(v->get_rect(l.layer()->number()));
                                    if(r.top == y)
                                    {
                                        getHash(ulHash,
                                                l.layer()->number(),
                                                pqY.top().first.left,
                                                pqY.top().first.right);
                                        if(v->net->name_ == net[0]->name_)
                                        {
                                            findCondRectAndDelete(agrConductors, v, y, isX);
                                        }
                                        if(auto f = lmp.find(layer_num); f!=lmp.end())
                                            f->second.erase(v);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if(not_first_line)
        {
            auto cy = design_conductors_y.find(y);
            if(cy != design_conductors_y.end())
            {
                std::stable_sort(cy->second.begin(), cy->second.end(), compareLeftRectCond);

                // сперва ищем новые агрессивные цепи
                for(auto & c : cy->second)
                {
                    if(c.cond->net->name_ == net[0]->name_)
                    {
                        findCondRectAndAdd(agrConductors, c.cond, y, isX);
                    }
                }

                // добавляем в статус всё что попало в хало
                for(auto & c : cy->second)
                {
                    if(c.cond->is_wire())
                    {
                        LGWire* w = static_cast<LGWire*>(c.cond);
                        TRecti r(w->get_rect());

                        int layer_num = techHelper_.conductorLayerIndex(w->layer->name());
                        if(not_in_halo(r.left, r.right, layer_num, agrConductors, isX))
                        {
                            continue;
                        }

                        addConductorToProfileMap(lmp, layer_num, w, r.left, r.right);
                        pqY.push(std::make_pair(r, w));
                        getHash(ulHash, w->layer->number(), r.left, r.right);
                    }
                    else if(c.cond->is_via())
                    {
                        LGVia * v = static_cast<LGVia*>(c.cond);
                        if(v && v->via)
                        {
                            for(const TVia::Layer& l: v->via->layers())
                            {
                                int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                                if(layer_num != -1)
                                {
                                    TRecti r(v->get_rect(l.layer()->number()));
                                    if(r.bottom == y)
                                    {
                                        if(not_in_halo(r.left, r.right, layer_num, agrConductors, isX))
                                        {
                                            continue;
                                        }
                                        pqY.push(std::make_pair(r, v));
                                        addConductorToProfileMap(lmp, layer_num, v, r.left, r.right);
                                        getHash(ulHash,
                                                l.layer()->number(),
                                                r.left,
                                                r.right);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        else // first line
        {
            // находим текущий аггрессивный проводник(и).
            for(auto & c : design_wires_l_cur)
            {
                LGWire* w = c;
                TRecti r(w->get_rect());
                if((r.bottom == y || (r.bottom < y && r.top > y))
                    && w && w->net->name_ == net[0]->name_)
                {
                    findCondRectAndAdd(agrConductors, c, y, isX);
                }
            }
            // также находим текущий аггрессивный проводник(и) среди via.
            for(auto & c : design_vias_l_cur)
            {
                LGVia * v = c;
                if(v && v->via && v->net && v->net->name_ == net[0]->name_)
                {
                    for(const TVia::Layer& l: v->via->layers())
                    {
                        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                        if(layer_num != -1)
                        {
                            if(l.layer()->number() != -1)
                            {
                                TRecti r(v->get_rect(l.layer()->number()));
                                if(r.bottom == y || (r.bottom < y && r.top > y))
                                {
                                    findCondRectAndAdd(agrConductors, c, x, isX);
                                }
                            }
                        }
                    }
                }
            }

            // поиск среди всех LGWire
            while(!design_wires_l_cur.empty())
            {
                LGWire* w = dynamic_cast<LGWire*>(design_wires_l_cur.back());
                design_wires_l_cur.pop_back();

                TRecti r(w->get_rect());

                int layer_num = techHelper_.conductorLayerIndex(w->layer->name());
                if(layer_num == -1
                    || not_in_halo(r.left, r.right, layer_num, agrConductors, isX))
                {
                    continue;
                }

                if(r.bottom == y || (r.bottom < y && r.top > y))
                {
                    // begining edge of conductor, add to current state
                    addConductorToProfileMap(lmp, layer_num, w, r.left, r.right);
                    pqY.push(std::make_pair(r, w));
                    getHash(ulHash, w->layer->number(), r.left, r.right);
                }
            }

            // поиск среди всех LGVia
            while(!design_vias_l_cur.empty())
            {
                LGVia * v = dynamic_cast<LGVia*>(design_vias_l_cur.back());
                design_vias_l_cur.pop_back();

                if(v && v->via)
                {
                    for(const TVia::Layer& l: v->via->layers())
                    {
                        int layer_num = techHelper_.conductorLayerIndex(l.layer()->name());
                        if(layer_num != -1) // only metalls
                        {
                            TRecti r(v->get_rect(l.layer()->number()));
                            if(not_in_halo(r.left, r.right, layer_num, agrConductors, isX))
                            {
                                continue;
                            }
                            // добавляем если мы в начале прямоугольника или в середине
                            if(r.bottom == y || (r.bottom < y && r.top > y))
                            {
                                addConductorToProfileMap(lmp, layer_num, v, r.left, r.right);
                                pqY.push(std::make_pair(r, v));
                                getHash(ulHash,
                                        l.layer()->number(),
                                        r.left,
                                        r.right);
                            }
                        }
                    }
                }
            }
        } // end first line

        if(ulHash != ulHashLast)
        {
            ulHashLast = ulHash;
            if(not_first_line)
            {
                // vertical pattern is changed, calculate capacinace
                dy = y - last_coord;
                construct_vertical_pattern2(lmp_prev, agrConductors_prev, net[0], isX, dy, last_coord, computeC);
            }
            lmp_prev = lmp;
            agrConductors_prev = agrConductors;
            last_coord = y;
        }

        not_first_line = true;
    }
    DBG_PRINTF("stop y - %f\n", getTime());

    sum_up_resistance(net[0]);

    return true;
}

bool DesignGeometry::scan2(const std::string& netNames, bool computeC) {
    DBG_PRINTF("scan2: %s\n", netNames.c_str());
    std::vector<TNet*> selectedNets;

    auto names = extractNetsNames(netNames, net_pin_map, ',');

    for (const auto& name : names) {
        TNet* net = const_cast<TNet*>(getNetByName(name, net_pin_map));
        if (net == nullptr) {
            std::cerr << "Unknow net:" << name << std::endl;
            return false;
        }
        selectedNets.push_back(net);
    }

    return scan2(selectedNets, computeC);
}
#endif // COMMENTED OUT: scan2

static double compute_silicon_w_r(double w, double ls, double rs, const conductor_layer * cl)
{
  double wte = cl->get_wire_top_enlargement_r();
  double wbe = cl->get_wire_bottom_enlargement_r();

  double left_bias = 0;
  double right_bias = 0;

  double w_biased = w + wbe + wte;
  if(cl->has_wee_r())
  {

    // ищем spacing слева

    left_bias = (ls > 0) ? cl->get_wee_r(w_biased, ls)
                                          : cl->get_wee_r(w_biased);
    right_bias = (rs > 0) ? cl->get_wee_r(w_biased, rs)
                                          : cl->get_wee_r(w_biased);
  }

  return w_biased + left_bias + right_bias;
}

static void accumulateWireResistance(
    LGConductor* cur_seg,
    const drawn_conductor_piece2d& cur_agr,
    double left_spacing, double right_spacing,
    double deltaD,
    const conductor_layer* cl,
    const Resistance* cur_res,
    size_t dir,
    double min_spacing)
{
    bool comp_res = (!cur_seg->isVert && !dir) || (cur_seg->isVert && dir);
    if (!comp_res || !cur_seg->is_wire() || !cur_res)
        return;

    if (left_spacing  < 0) left_spacing  = 10.0 * min_spacing;
    if (right_spacing < 0) right_spacing = 10.0 * min_spacing;

    Resistance::ResParams rp;
    rp.spacing   = std::min(left_spacing, right_spacing);
    rp.width     = compute_silicon_w_r(cur_agr.width, left_spacing, right_spacing, cl);
    rp.thickness = cl->get_thickness();

    double rr = cur_res->value(&rp);
    cur_seg->resistance += (rr * deltaD) / rp.width;
}

// Собирает отсортированные уникальные координаты станций для scanline.
// Также вызывает start_coords_x/y для инициализации состояния слоёв.
static std::vector<int> buildScanStations(
    std::vector<layer_geometry>& geom,
    int down_layer, int top_layer, size_t dir)
{
    std::vector<int> stations;
    for (int i = down_layer; i <= top_layer; i++) {
        layer_geometry& lg = geom[i];
        if (dir) {
            stations.insert(stations.end(), lg.Ys.begin(), lg.Ys.end());
            lg.start_coords_y();
        } else {
            stations.insert(stations.end(), lg.Xs.begin(), lg.Xs.end());
            lg.start_coords_x();
        }
    }
    std::sort(stations.begin(), stations.end());
    stations.erase(std::unique(stations.begin(), stations.end()), stations.end());
    return stations;
}

// ============================================================================
// ФУНКЦИЯ: countScanAllStations - точный предподсчёт итераций scanAll
// ============================================================================
// Реплицирует логику построения all_stations (окно [ln-2, ln+2], sort+unique)
// без выполнения каких-либо вычислений. Стоимость пренебрежимо мала.
// ============================================================================
long long DesignGeometry::countScanAllStations() const
{
    long long total = 0;
    std::vector<int> stations;

    for (size_t ln = 0; ln < m_layer_geometry.size(); ++ln)
    {
        if (m_layer_geometry[ln].is_empty()) {
            continue;
        }

        size_t fromLayer = 0;
        if (ln > 2) {
            fromLayer = ln - 2;
        }
        size_t toLayer  = m_layer_geometry.size() - 1;
        if (ln + 2 < toLayer) {
            toLayer = ln + 2;
        }

        for (int dir = 0; dir < 2; ++dir)
        {
            stations.clear();
            for (size_t l = fromLayer; l <= toLayer; ++l)
            {
                const layer_geometry& lg = m_layer_geometry[l];
                const auto& coords = dir ? lg.Ys : lg.Xs;
                stations.insert(stations.end(), coords.begin(), coords.end());
            }
            std::sort(stations.begin(), stations.end());
            stations.erase(std::unique(stations.begin(), stations.end()), stations.end());

            // Цикл по xi идёт до size()-1 (участок [xi, xi+1))
            if (stations.size() > 1)
                total += static_cast<long long>(stations.size() - 1);
        }
    }
    return total;
}

// Получение имени цепи из индекса сегмента
std::string DesignGeometry::getNetNameBySegId(int id) const
{
    std::string name = "";
    std::multimap<int,int>::const_iterator it = segment2net.find(id);
    if(it != segment2net.end()) {
        name = def->get_net_name_by_id(it->second);
    }
    return name;
}

// ============================================================================
// 1) Добавление не экстрагированных и уравнивание экстрагированных каплингов.
// 2) Запись ёмкостей в БД вывода.
// ============================================================================
void DesignGeometry::matchCaplings()
{
    if (cc && !cc->result_caps_map.empty()) {
        std::map<std::pair<int,int>,double > missed_caps_map;
        int segSize = segments.size() + num_unsegment_wires + num_unsegment_vias;
        for(auto & mit : cc->result_caps_map) {
            if(mit.first.first > segSize || mit.first.second > segSize) {
                continue;
            }
            if(mit.first.second >= segSize) {
                continue;
            }

            std::multimap<int,int>::iterator it1 = segment2net.find(mit.first.first);
            if(it1 == segment2net.end())
                continue;

            std::multimap<int,int>::iterator it2 = segment2net.find(mit.first.second);
            if(it2 == segment2net.end())
                continue;

            int net_num_first = it1->second;
            int net_num_second = it2->second;
            if (net_num_first == net_num_second) continue;

            double c = mit.second;
            double c2 = 0;
            std::pair<int,int> reverse_pp = std::make_pair(mit.first.second, mit.first.first);
            auto it3 = cc->result_caps_map.find(reverse_pp);

            if(it3 != cc->result_caps_map.end())
                c2 = it3->second;

            if(mit.first.second)
            {
                if(c != 0 && c2 != 0)
                {
                    c = 0.5 * (c + c2);
                    mit.second = c;
                    it3->second = c;
                }
                else if(c2 != 0)
                {
                    mit.second = c2;
                }
                else
                {
                    missed_caps_map[reverse_pp] = c;
                }

            }

            opd.addCap(mit.first, std::abs(mit.second));
        }

        for(auto & mit2 : missed_caps_map) {
            opd.addCap(mit2.first, std::abs(mit2.second));
        }
    }
}

// ============================================================================
// ФУНКЦИЯ: scanAll - Основной алгоритм расчёта паразитных ёмкостей и сопротивлений
// ============================================================================
// 
// НАЗНАЧЕНИЕ:
//   Scanline-алгоритм для вычисления parasitic capacitance и resistance
//   в многослойной интегральной схеме.
//
// ПАРАМЕТРЫ:
//   computeC  - флаг: вычислять ли ёмкости (true) или только сопротивления (false)
//   netPatternsForCapacitance  - список имён/паттернов цепей для расчёта ёмкостей (пустой = все цепи)
//
// ВОЗВРАТ:
//   true  - успешное выполнение
//   false - ошибка (например, не найдены цепи по паттерну)
//
// АЛГОРИТМ:
//   1. Инициализация: валидация цепей, подготовка данных
//   2. Цикл по слоям: для каждого слоя металлизации
//      2.1. Цикл по направлениям (X, Y)
//      2.2. Scanline loop: движение по координатам
//           - Построение 2D-паттерна окружения проводника
//           - Вызов BEM solver для расчёта ёмкостей
//           - Расчёт сопротивлений с учётом WEE
//   3. Агрегация результатов
//
// ============================================================================

void DesignGeometry::aggregateSegmentResistances()
{
    for (auto& c : get_design_wires()) {
        if (c->net->use_ == NetUse::power || c->net->use_ == NetUse::ground)
            continue;
        if(!selectedNetsForCalc_.empty() && selectedNetsForCalc_.find(c->net->id_) == selectedNetsForCalc_.end())
            continue;
        if (c->segment_num > 0) {
            opd.addRes(c->net->name_, segments[c->segment_num - 1], c->resistance);
        }
    }

    for (auto& c : get_design_vias()) {
        LGVia* v = c;
        if (!v || v->connections.empty())
            continue;
        if (c->net->use_ == NetUse::power || c->net->use_ == NetUse::ground)
            continue;
        if(!selectedNetsForCalc_.empty() && selectedNetsForCalc_.find(c->net->id_) == selectedNetsForCalc_.end())
            continue;
        if (v->segment_num > 0) {
            opd.addRes(c->net->name_, segments[v->segment_num - 1], c->resistance);
        }
    }
}

bool DesignGeometry::prepareNetScope(const std::vector<std::string>& netPatterns)
{
    std::set<std::string> matchedNets;

    if (!netPatterns.empty()) {
        for (const std::string& pattern : netPatterns) {
            auto nets = netsForPattern(pattern, net_pin_map);
            matchedNets.insert(nets.begin(), nets.end());
        }
        if (matchedNets.empty()) {
            LOG_ERROR_F("failed to find any networks for these patterns - '%s'",
                        utils::toQStringList(netPatterns).join(",").toStdString().c_str());
            return false;
        }
    }

    // Логируем режим работы — тест TestTclExecuteScriptWires::test_used_algo
    // читает лог и проверяет какая версия алгоритма использовалась (ALL или SELECTIVE)
    opd.addNet("0");

    if (matchedNets.empty()) {
        LOG_DEBUG("start scanAll for 'ALL' networks");
        std::set<std::string> allNets;
        for (const auto& net : def->get_net_map())
            allNets.emplace(net.first);
        for (const auto& net : def->get_special_net_map())
            allNets.emplace(net.first);
        for (auto it = allNets.rbegin(); it != allNets.rend(); ++it)
            opd.addNet(*it);
    } else {
        LOG_DEBUG_F("start scanAll for these '%s' networks",
                    utils::toQStringList({matchedNets.begin(), matchedNets.end()})
                        .join(",").toStdString().c_str());
    }

    selectedNetsForCalc_.clear();
    const auto& netMap = def->get_net_map();
    for (const auto& netName : matchedNets) {
        auto it = netMap.find(netName);
        if (it != netMap.end()) {
            selectedNetsForCalc_.insert(it->second->id_);
            opd.addNet(netName);
        }
    }

    return true;
}

bool DesignGeometry::scanAll(bool computeC, const std::vector<std::string>& netPatternsForCapacitance)
{
  LOG_DEBUG_F("runnning scanAll with '%s'", utils::toQStringList(netPatternsForCapacitance).join(",").toStdString().c_str());

  if (!prepareNetScope(netPatternsForCapacitance))
      return false;

  // ============================================================================
  // БЛОК 3: ПОДГОТОВКА ГЕОМЕТРИЧЕСКИХ ДАННЫХ
  // ============================================================================
  // Для каждого слоя подготавливаем массивы координат (Xs, Ys).
  // Это координаты границ всех проводников на слое, отсортированные.
  // Используются для определения позиций scanline.
  
  for(auto & q : m_layer_geometry)
    q.prepare_coord_arrays();

  // ============================================================================
  // БЛОК 4: КОНСТАНТЫ АЛГОРИТМА
  // ============================================================================
  
  // haloD = (min_width + min_spacing) × coeff — радиус поиска соседей.
  // На расстоянии > haloD влияние соседей пренебрежимо мало (<1-5%).
  double coeff = 5.0;

  // Множитель для преобразования из database units в микроны.
  double mul = 1.0 / def->get_dbu();

#ifdef ENABLE_DEBUGGER
  // ============================================================================
  // ОТЛАДОЧНЫЙ КОЛЛЕКТОР (визуальный отладчик scanAll)
  // ============================================================================
  // Если режим отладки включён — собираем события PatternMatch/PatternMiss.
  // Флаг проверяется один раз (atomic relaxed load), накладные расходы минимальны.
  // Буфер очищается в начале каждого расчёта чтобы не накапливать старые данные.

  ScanDebugCollector& scanDbg = ScanDebugCollector::instance();
  const bool scanDebugOn = scanDbg.isEnabled();
  if (scanDebugOn)
      scanDbg.clear();

  // Вспомогательная лямбда: снимает срез проводников из cc2d.
  // Конвертируем обратно в DBU (/ mul), т.к. ConverterPixelMicron работает в DBU.
  auto buildWireSlices = [mul](const ConductorConf2D& cc2d_ref) {
      std::vector<ScanDebugEvent::WireSlice> slices;
      for (size_t i = 0; i < cc2d_ref.get_conductors_size(); ++i) {
          const auto& w = cc2d_ref.get_drawn_conductor_piece(i);
          slices.push_back({ w.pos / mul, w.width / mul, w.metal_num, w.net_number });
      }
      return slices;
  };
#endif


  // ============================================================================
  // БЛОК 5: ИНИЦИАЛИЗАЦИЯ ХРАНИЛИЩА РЕЗУЛЬТАТОВ
  // ============================================================================
  // ComputedCaps - контейнер для результатов расчёта ёмкостей.
  // Содержит result_caps_map: map<pair<net1, net2>, capacitance>
  // Пересоздаётся при каждом запуске — гарантированный сброс всех полей.
  cc = std::make_unique<ComputedCaps>();

  opd.init(def, &segment2net, &segments);

  // ============================================================================
  // СБРОС СОСТОЯНИЯ ПРЕДЫДУЩЕГО ЗАПУСКА
  // ============================================================================
  // При повторном запуске (например, после отмены) результаты предыдущего
  // (возможно частичного) запуска должны быть очищены, иначе данные
  // накапливаются через += и приводят к некорректным результатам или крашу.
  computed_resistance.clear();

  for (auto* w : design_wires)
      w->resistance = 0.0;
  for (auto* v : design_vias)
      v->resistance = 0.0;

  // ============================================================================
  // ОСНОВНОЙ ЦИКЛ: ОБРАБОТКА ВСЕХ СЛОЁВ
  // ============================================================================

  const char* env = std::getenv("EXT_USE_ML");
  bool useMl = env && std::string(env) == "1";

  CapacitanceSolver capSolver = [&]() {
      if (useMl) {
          return CapacitanceSolver(buildMlEngine(), prc, mul, def, this);
      } else {
          return CapacitanceSolver(buildPatternEngine(prc), prc, mul, def, this);
      }
  }();
  CapacitanceSolver bemSolver(buildBemOnlyEngine(), prc, mul, def, this);

  // Вычисляем точное кол-во станций через отдельную функцию (O(N log N), дёшево).
  // Результат: прогресс 0→100 возникает ровно один раз, без переполнения и зазора на 100%.
  const long long totalGlobalStations = countScanAllStations();
  long long globalStationsDone = 0;
  int progressPrinted = 0;

  long long number_long_conductors = 0;

  // Цикл по всем слоям металлизации (обычно Metal1, Metal2, ..., MetalN)
  for(int ln(0); ln < int(m_layer_geometry.size()); ln++)
  {
    // ============================================================================
    // БЛОК 6: ПОДГОТОВКА КОНТЕКСТА СЛОЯ
    // ============================================================================
    
    // Определяем диапазон слоёв для анализа coupling capacitance:
    // - down_layer: ln-2 (два слоя ниже)
    // - top_layer:  ln+2 (два слоя выше)
    // Влияние слоёв дальше ±2 считается пренебрежимо малым.
    int down_layer = std::max(ln - 2, 0);
    int top_layer = std::min(ln + 2, int(m_layer_geometry.size() - 1));
    
    // Получаем параметры технологического процесса для текущего слоя
    const conductor_layer * cl = prc->get_conductor(ln);
    const Resistance * cur_res = cl->get_resistance();  // Параметры сопротивления
    
    // Ссылка на геометрию активного слоя (для которого вычисляем паразиты)
    layer_geometry& active_lg(m_layer_geometry[ln]);

    // Пропускаем пустые слои (нет проводников)
    if(active_lg.is_empty())
        continue;

    // Вычисляем halo для текущего слоя
    // haloD = (min_width + min_spacing) × coeff
    // Определяет радиус поиска соседних проводников
    double mw = cl->get_min_width();     // Минимальная ширина проводника на слое
    double ms = cl->get_min_spacing();   // Минимальное расстояние между проводниками
    double haloD = (mw + ms) * coeff;

    NeighborContextBuilder contextBuilder(m_layer_geometry, haloD);

    // ============================================================================
    // ЦИКЛ ПО НАПРАВЛЕНИЯМ СКАНИРОВАНИЯ
    // ============================================================================
    // dir = 0: сканирование по X (вертикальная scanline, движется слева направо)
    // dir = 1: сканирование по Y (горизонтальная scanline, движется снизу вверх)
    //
    // ❓ ВОПРОС: Почему нужны оба направления?
    // ✅ ОТВЕТ: Разные направления необходимы, чтобы видеть ВСЕ взаимные
    //    ёмкости. При горизонтальном сканировании видны ёмкости между
    //    вертикальными проводниками, при вертикальном — между горизонтальными.

    for(size_t dir = 0; dir < 2; dir++)
    {
      auto all_stations = buildScanStations(m_layer_geometry, down_layer, top_layer, dir);

      // Между соседними станциями геометрия не меняется →
      // одна 2D-модель покрывает весь участок длиной deltaD.
      for(int xi = 0; xi < int(all_stations.size() - 1); xi++)
      {
          // Текущая координата scanline
          int CurCoord = all_stations[xi];
          
          // Расстояние до следующей станции (в database units)
          int deltaCoord = all_stations[xi + 1] - CurCoord;
          
          // Расстояние в физических единицах (микроны)
          // Используется для интегрирования: C_total = C_per_length × deltaD
          double deltaD = deltaCoord * mul;
          
          // Перемещаем scanline на CurCoord для всех слоёв окна [down_layer, top_layer].
          // fill_conductors() заполняет conductors/pt_conductors на текущей позиции.
          
          for(int i = down_layer; i <= top_layer; i++)
          {
            layer_geometry& lg(m_layer_geometry[i]);
            lg.move_to_coord(CurCoord);
            lg.fill_conductors(*get_def(), segments.size());
          }

          // Для каждого проводника активного слоя: строим 2D-окружение,
          // вычисляем ёмкости и сопротивление.
          
          for(int ci = 0; ci < active_lg.conductors.size(); ci++)
          {
            // Текущий проводник (aggressor)
            drawn_conductor_piece2d& cur_agr(active_lg.conductors[ci]);
            LGConductor * cur_seg(active_lg.pt_conductors[ci]);
            
            // ======================================================================
            // ПРОВЕРКА: КОРОТКИЙ vs ДЛИННЫЙ ПРОВОДНИК
            // ======================================================================
            // ❓ ВОПРОС (Q001): Почему длинные проводники пропускаются?
            // ⚠️ ОТВЕТ: Для длинных проводников (width > haloD) расчёт
            //    ёмкостей НЕ РЕАЛИЗОВАН! Это TODO. Короткие обрабатываются
            //    во второй ветке if-else. Для длинных — нужна отдельная
            //    реализация.
            
            if(cur_agr.width > haloD)
            {
                number_long_conductors++;

                double X       = cur_agr.pos;
                double x_left  = X - (cur_agr.width / 2.0 + haloD);
                double x_right = X + (cur_agr.width / 2.0 + haloD);

                NeighborContext ctx = contextBuilder.build(ln, ci, cur_agr, x_left, x_right, dir);
                ConductorConf2D& cc2d = ctx.cc2d;

                if (cc2d.get_conductors_size()) {
                    cc2d.center_conductors(X);

                    bool shouldComputeCapacitance =
                        selectedNetsForCalc_.empty() ||
                        selectedNetsForCalc_.count(cur_seg->net->id_);

                    if (computeC && shouldComputeCapacitance) {
                        auto result = bemSolver.compute(ctx, ln, deltaD);
                        for (const auto& c : result.contributions)
                            cc->result_caps_map[c.key] += c.value;
                    }

#ifdef ENABLE_DEBUGGER
                    if (scanDebugOn) {
                        std::string layerName = prc->get_conductor(ln)->get_name();
                        scanDbg.recordLongConductor(
                            ln, layerName, (int)dir,
                            (double)CurCoord, (double)all_stations[xi + 1],
                            X / mul, x_left / mul, x_right / mul,
                            ctx.patternDescr,
                            mul, cc2d, buildWireSlices(cc2d));
                    }
#endif
                }

                accumulateWireResistance(cur_seg, cur_agr,
                    ctx.left_spacing, ctx.right_spacing,
                    deltaD, cl, cur_res, dir, ms);
            }
            else
            {
                // ====================================================================
                // КОРОТКИЙ ПРОВОДНИК: ПОСТРОЕНИЕ 2D-ПАТТЕРНА
                // ====================================================================
                
                // Позиция центра проводника
                double X = cur_agr.pos;
                
                // Границы окна поиска соседей (halo)
                double x_left = X - haloD;
                double x_right = X + haloD;

                // Собираем 2D-окружение: соседи слева/справа и на ±2 слоях.
                NeighborContext ctx = contextBuilder.build(ln, ci, cur_agr, x_left, x_right, dir);

                ConductorConf2D& cc2d = ctx.cc2d;
                double left_spacing  = ctx.left_spacing;
                double right_spacing = ctx.right_spacing;


                // Расчёт ёмкостей: PatternEngine (быстро) → BEM fallback (медленно).
                // capSolver.compute() возвращает contributions без side-effects —
                // аккумуляция здесь намеренна: легко заменить на thread-local буфер.
                if(cc2d.get_conductors_size())
                {
                  cc2d.center_conductors(X);

                  bool shouldComputeCapacitance =
                      selectedNetsForCalc_.empty() ||
                      selectedNetsForCalc_.count(cur_seg->net->id_);

                  if (computeC && shouldComputeCapacitance) {
                      auto result = capSolver.compute(ctx, ln, deltaD);
                      for (const auto& c : result.contributions)
                          cc->result_caps_map[c.key] += c.value;
#ifdef ENABLE_DEBUGGER
                      if (scanDebugOn) {
                          std::string layerName = prc->get_conductor(ln)->get_name();
                          auto slices = buildWireSlices(cc2d);
                          if (result.matched)
                              scanDbg.recordMatch(
                                  ln, layerName, (int)dir,
                                  (double)CurCoord, (double)all_stations[xi + 1],
                                  X / mul, x_left / mul, x_right / mul,
                                  ctx.patternDescr, result.ruleName.data(),
                                  mul, cc2d, std::move(slices));
                          else
                              scanDbg.recordMiss(
                                  ln, layerName, (int)dir,
                                  (double)CurCoord, (double)all_stations[xi + 1],
                                  X / mul, x_left / mul, x_right / mul,
                                  ctx.patternDescr,
                                  mul, cc2d, std::move(slices));
                      }
#endif
                  }

                }

               // Расчёт сопротивления с учётом WEE (Wire Edge Effect).
               accumulateWireResistance(cur_seg, cur_agr,
                   left_spacing, right_spacing,
                   deltaD, cl, cur_res, dir, ms);
            }
          }

          // ====================================================================
          // ОБНОВЛЕНИЕ ПРОГРЕССА И ПРОВЕРКА ОТМЕНЫ
          // ====================================================================
          ++globalStationsDone;
          if (totalGlobalStations > 0) {
              if (onProgress_) {
                  onProgress_(globalStationsDone, totalGlobalStations);
              } else {
                  int pct = static_cast<int>(globalStationsDone * 100 / totalGlobalStations);
                  if (pct - progressPrinted >= 5) {
                      progressPrinted = pct;
                      std::cout << "Scan: " << progressPrinted << "%" << std::endl;
                  }
              }
          }
          if (cancelRequested_.load(std::memory_order_relaxed))
              return false;  // Досрочный выход — инициирован из главного потока



      }  // Конец цикла по станциям (xi)
    }  // Конец цикла по направлениям (dir)
  }  // Конец цикла по слоям (ln)

  LOG_INFO_F("Long conductors processed with forced BEM (width > haloD): %lld", number_long_conductors);

  capSolver.logStats("Pattern");
  bemSolver.logStats("BEM (long conductors)");

  matchCaplings();

  aggregateSegmentResistances();

  return true;
}  // Конец функции scanAll

#if 0
bool DesignGeometry :: scanAll_old(bool computeC, const std::vector<std::string>& netNames)
{
    LOG_DEBUG_F("runnning scanAll with '%s'", utils::toQStringList(netNames).join(",").toStdString().c_str());
    std::set<std::string> matchedNets;

    if (!netNames.empty()) {
        for (const std::string& name : netNames) {
            auto nets = netsForPattern(name, net_pin_map);
            matchedNets.insert(nets.begin(), nets.end());
        }

        if (matchedNets.empty()) {
            LOG_ERROR_F("failed to find any networks for these patterns - '%s'", utils::toQStringList(netNames).join(",").toStdString().c_str());
            return false;
        }
    }

    const TBbox2Di dieBB = def->get_die_area();
    std::map<int, MetalProfile> lmp; // статус сканлайна: номер слоя металла - профиль в этом слое
    LGConductor* agr_nets_conductor; // текущая агрессивная цепь в текущем сечении


    std :: cout << "Preparation: " ;
    int sz = design_conductors_x.size();
    int Tprc = 0;
    int nn = 0;
    for(auto x : design_conductors_x)
      {
        std :: stable_sort(x.second.begin(), x.second.end(), compareBottomRectCond);
        nn ++;
        double pr = 100.0 * nn / sz;
        if(pr - Tprc > 5)
          {
            Tprc = pr;
            if(pr >= 100)
              std :: cout << "100%." << std :: endl;
            else
              std :: cout << Tprc << "% ";
            std :: cout.flush();
          }
      }


    std :: cout.flush();

    nn = 0;
    Tprc = 0;
    sz = design_conductors_y.size();
    for(auto y : design_conductors_y)
      {
        std :: stable_sort(y.second.begin(), y.second.end(), compareLeftRectCond);
        nn ++;
        double pr = 100.0 * nn / sz;
        if(pr - Tprc > 5)
          {
            Tprc = pr;
            if(pr >= 100)
              std :: cout << "100%." << std :: endl;
            else
              std :: cout << Tprc << "% ";
            std :: cout.flush();
          }
      }

    std :: cout << "Done." << std :: endl;
    std :: cout.flush();

    compute_c_flag.resize(def->get_count_of_nets());
    if(matchedNets.empty()) {
      LOG_DEBUG("start scanAll for 'ALL' networks");
      std :: fill(compute_c_flag.begin(), compute_c_flag.end(), true);
    } else {
      LOG_DEBUG_F("start scanAll for these '%s' networks", utils::toQStringList({matchedNets.begin(), matchedNets.end()}).join(",").toStdString().c_str());
      std :: fill(compute_c_flag.begin(), compute_c_flag.end(), false);
      for(auto nn : matchedNets)
        {
          auto & nm = def->get_net_map();
          auto it = nm.find(nn);
          if(it != nm.end())
            {
              compute_c_flag[it->second->id_] = true;
            }
        }
    }

    int layerLow = 0;
    int layerUp = 0;
    int layerHalo = 1;

    auto cmpX = [](std::pair<TRecti, LGConductor*> left, std::pair<TRecti, LGConductor*> right)
    {
        return (left.first.right) > (right.first.right);
    };
    std::priority_queue<std::pair<TRecti, LGConductor*>, std::vector<std::pair<TRecti, LGConductor*>>, decltype(cmpX)> pqX(cmpX);

    auto cmpY = [](std::pair<TRecti, LGConductor*> bottom, std::pair<TRecti, LGConductor*> top)
    {
        return (bottom.first.top) > (top.first.top);
    };
    std::priority_queue<std::pair<TRecti, LGConductor*>, std::vector<std::pair<TRecti, LGConductor*>>, decltype(cmpY)> pqY(cmpY);

    unsigned long ulHash = 0;
    unsigned long ulHashLast = 0;
    int last_coord = dieBB.left;
    int x = dieBB.left;
    int y = dieBB.bottom;
    int dx = 0;
    int dy = 0;
    int dx2 = 0; // for self-check
    int dy2 = 0; // for self-check
    int x_sum = 0; // for testing
    int y_sum = 0; // for testing
    int csz = static_cast<int>(prc->get_conductors_size());

    setIsVertical();

    int llyaer_num = def->get_lef()->layers().count();
    std :: vector<int> layer_map_num;
    layer_map_num.resize(llyaer_num);
    for(int q(0); q < llyaer_num; q++)
      {
        //layer_map_num[]
        //std :: cerr << "q = " << q << " layer_num = " << def->get_lef()->layers().get(q)->number() << std :: endl;
        const TLayer * l = def->get_lef()->layers().get(q);
        int layer_num = techHelper_.conductorLayerIndex(l->name());
        //std :: cerr << "q = " << q << " layer_num = " << layer_num << std :: endl;
        layer_map_num[q] = layer_num;
      }

    // проходим по всем металлическим слоям
    std :: cout << "Total " << csz << " layers to scan" << std :: endl;
    for(int cn(0); cn < csz; cn++)
    {
        std :: cout << "Scanning layer " << cn << std :: endl;
        layerLow = cn - layerHalo;
        layerUp  = cn + layerHalo;
        if(layerLow < 0)
            layerLow = 0;
        if(layerUp >= csz)
            layerUp = csz - 1;

        for(auto & l : lmp)
            l.second.clear();
        lmp.clear();
        ulHash = 0;
        ulHashLast = 0;
        last_coord = dieBB.left;
        x = dieBB.left;
        dx = 0;
        dx2 = 0;
        x_sum = 0;

        double st_p = 100.0 / all_geometry_x_.size();
        double part = 0;
        int part_i = 0;
        std :: cout << "Vertical: 0";



        for(std::map<int, std::set<int>>::iterator it = all_geometry_x_.begin(); it != all_geometry_x_.end(); ++it)
        {
            x = it->first;
            if(!pqX.empty())
            {
                if(pqX.top().first.right == x)
                {
                    for (; pqX.top().first.right == x && !pqX.empty(); pqX.pop())
                    {
                        if(pqX.top().second->is_wire())
                        {
                            LGWire* w = dynamic_cast<LGWire*>(pqX.top().second);
                            if(w)
                            {
                                getHash(ulHash,
                                        w->layer->number(),
                                        w->get_rect().bottom,
                                        w->get_rect().top);
                                if(auto f = lmp.find(layer_map_num[w->layer->number()]); f!=lmp.end())
                                {
                                    f->second.erase(w);
                                }
                            }
                        }
                        else if(pqX.top().second->is_via())
                        {
                            LGVia * v = dynamic_cast<LGVia*>(pqX.top().second);
                            if(v && v->via)
                            {
                                for(const TVia::Layer& l: v->via->layers())
                                {
                                    int layer_num = layer_map_num[l.layer()->number()];
                                    if(layer_num != -1)
                                    {
                                        if(l.layer()->number() != -1)
                                        {
                                            //TRecti r(v->get_rect(l.layer()->number()));
                                            TRecti r(l.layer_rect(v->pt));
                                            if(r.right == x)
                                            {
                                                getHash(ulHash,
                                                        l.layer()->number(),
                                                        pqX.top().first.bottom,
                                                        pqX.top().first.top);
                                                if(auto f = lmp.find(layer_num); f!=lmp.end())
                                                    f->second.erase(v);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            } // !pqX.empty()

            auto cx = design_conductors_x.find(x);
            if(cx != design_conductors_x.end())
            {
               // std::stable_sort(cx->second.begin(), cx->second.end(), compareBottom);

                for(auto & c : cx->second)
                {
                    if(c.cond->is_wire())
                    {
                        LGWire* w = static_cast<LGWire*>(c.cond);
                        int layer_num = layer_map_num[w->layer->number()];
                        if(layer_num < layerLow || layer_num > layerUp)
                            continue;

                        TRecti r(w->get_rect());
                        pqX.push(std::make_pair(r, w));
                        getHash(ulHash, w->layer->number(), r.bottom, r.top);

                        addConductorToProfileMap(lmp, layer_num, w, r.bottom, r.top);
                    }
                    else if(c.cond->is_via())
                    {
                        LGVia * v = static_cast<LGVia*>(c.cond);
                        if(v && v->via)
                        {
                            for(const TVia::Layer& l: v->via->layers())
                            {
                                int layer_num = layer_map_num[l.layer()->number()];
                                if(layer_num != -1)
                                {
                                    if(layer_num >= layerLow && layer_num <= layerUp)
                                    {
                                        if(l.layer()->number() != -1)
                                        {
                                            TRecti r(l.layer_rect(v->pt));
                                            if(r.left == x)
                                            {
                                                pqX.push(std::make_pair(r, v));
                                                addConductorToProfileMap(lmp, layer_num, v, r.bottom, r.top);
                                                getHash(ulHash,
                                                        l.layer()->number(),
                                                        r.bottom,
                                                        r.top);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            if(ulHash != ulHashLast)
            {
                ulHashLast = ulHash;
                // vertical pattern is changed, calculate capacitance
                int x_next = 0;
                std::map<int, std::set<int>>::iterator it_next = it;
                ++it_next;
                bool within_layers = false;
                for(;it_next != all_geometry_x_.end();)
                {
                    for(std::set<int>::iterator it_layer = it_next->second.begin(); it_layer != it_next->second.end(); ++it_layer)
                    {
                        if(*it_layer >= layerLow && *it_layer <= layerUp)
                        {
                            within_layers = true;
                            break;
                        }
                    }
                    if(within_layers)
                    {
                        break;
                    }
                    else
                    {
                        ++it_next;
                    }
                }
                if(within_layers)
                {
                    x_next = it_next->first;

                    dx2 = x - last_coord;
                    if(dx > 0)
                    {
                        if(dx != dx2)
                        {
                            DBG_PRINTF("WARNING: self-test: predicted dx=%i and actual dx2=%i differ!\n", dx, dx2);
                        }
                    }
                    last_coord = x;
                    dx = x_next - x;
                    construct_vertical_pattern3(lmp, static_cast<int>(cn), true, x, dx, computeC);
                    x_sum += dx;
                }
                // else
                // {
                //     DBG_PRINTF("pvr   scanAll: WARNING: dx was not calculated!\n");
                // }
            }
            part += st_p;
            if(part - part_i > 5)
            {
              part_i += 5;
              std :: cout << " " << part_i ;
              std :: cout.flush();
            }
        }

        std :: cout << " 100." << std :: endl;

        DBG_PRINTF("stop x - %f\n", getTime());
        DBG_PRINTF("pvr scanAll: x_sum=%d\n", x_sum);

        for(auto & l : lmp)
            l.second.clear();
        lmp.clear();
        ulHash = 0;
        ulHashLast = 0;
        last_coord = dieBB.bottom;
        y = dieBB.bottom;
        dy = 0;
        dy2 = 0;
        y_sum = 0;

        st_p = 100.0 / all_geometry_y_.size();
        part = 0;
        part_i = 0;
        std :: cout << "Horizontal: 0";
        for(std::map<int,std::set<int>>::iterator it = all_geometry_y_.begin(); it != all_geometry_y_.end(); ++it)
        {
            y = it->first;
            if(!pqY.empty())
            {
                if(pqY.top().first.top == y)
                {
                    for (; pqY.top().first.top == y && !pqY.empty(); pqY.pop())
                    {
                        if(pqY.top().second->is_wire())
                        {
                            LGWire* w = dynamic_cast<LGWire*>(pqY.top().second);
                            if(w)
                            {
                                getHash(ulHash,
                                        w->layer->number(),
                                        w->get_rect().left,
                                        w->get_rect().right);
                                if(auto f = lmp.find(layer_map_num[w->layer->number()]); f!=lmp.end())
                                    f->second.erase(w);
                            }
                        }
                        else if(pqY.top().second->is_via())
                        {
                            LGVia * v = dynamic_cast<LGVia*>(pqY.top().second);
                            if(v && v->via)
                            {
                                for(const TVia::Layer& l: v->via->layers())
                                {
                                    int layer_num = layer_map_num[l.layer()->number()];
                                    if(layer_num != -1)
                                    {
                                        if(l.layer()->number() != -1)
                                        {
                                            TRecti r(l.layer_rect(v->pt));
                                            if(r.top == y)
                                            {
                                                getHash(ulHash,
                                                        l.layer()->number(),
                                                        pqY.top().first.left,
                                                        pqY.top().first.right);
                                                if(auto f = lmp.find(layer_num); f!=lmp.end())
                                                    f->second.erase(v);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            } // !pqY.empty()

            auto cy = design_conductors_y.find(y);
            if(cy != design_conductors_y.end())
            {
               // std::stable_sort(cy->second.begin(), cy->second.end(), compareLeft);

                for(auto & c : cy->second)
                {
                    if(c.cond->is_wire())
                    {
                        LGWire* w = static_cast<LGWire*>(c.cond);
                        int layer_num = layer_map_num[w->layer->number()];
                        if(layer_num < layerLow || layer_num > layerUp)
                            continue;

                        TRecti r(w->get_rect());
                        pqY.push(std::make_pair(r, w));
                        getHash(ulHash, w->layer->number(), r.left, r.right);

                        addConductorToProfileMap(lmp, layer_num, w, r.left, r.right);
                    }
                    else if(c.cond->is_via())
                    {
                        LGVia * v = static_cast<LGVia*>(c.cond);
                        if(v && v->via)
                        {
                            for(const TVia::Layer& l: v->via->layers())
                            {
                                int layer_num = layer_map_num[l.layer()->number()];
                                if(layer_num != -1)
                                {
                                    if(layer_num >= layerLow && layer_num <= layerUp)
                                    {
                                        if(l.layer()->number() != -1)
                                        {
                                            TRecti r(l.layer_rect(v->pt));
                                            if(r.bottom == y)
                                            {
                                                pqY.push(std::make_pair(r, v));
                                                addConductorToProfileMap(lmp, layer_num, v, r.left, r.right);
                                                getHash(ulHash,
                                                        l.layer()->number(),
                                                        r.left,
                                                        r.right);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            if(ulHash != ulHashLast)
            {
                ulHashLast = ulHash;
                // vertical pattern is changed, calculate capacitance
                int y_next = 0;
                std::map<int, std::set<int>>::iterator it_next = it;
                ++it_next;
                bool within_layers = false;
                for(;it_next != all_geometry_y_.end();)
                {
                    for(std::set<int>::iterator it_layer = it_next->second.begin(); it_layer != it_next->second.end(); ++it_layer)
                    {
                        if(*it_layer >= layerLow && *it_layer <= layerUp)
                        {
                            within_layers = true;
                            break;
                        }
                    }
                    if(within_layers)
                    {
                        break;
                    }
                    else
                    {
                        ++it_next;
                    }
                }
                if(within_layers)
                {
                    y_next = it_next->first;

                    dy2 = y - last_coord;
                    if(dy > 0)
                    {
                        if(dy != dy2)
                        {
                            DBG_PRINTF("WARNING: self-test: predicted dy=%i and actual dy2=%i differ!\n", dy, dy2);
                        }
                    }
                    last_coord = y;
                    dy = y_next - y;
                    construct_vertical_pattern3(lmp, static_cast<int>(cn), false, y, dy, computeC);
                    y_sum += dy;
                }
                // else
                // {
                //     DBG_PRINTF("pvr   scanAll: WARNING: dy was not calculated!\n");
                // }
            }
            part += st_p;
            if(part - part_i > 5)
            {
              part_i += 5;
              std :: cout << " " << part_i ;
              std :: cout.flush();
            }
        }
        DBG_PRINTF("stop y - %f\n", getTime());
        DBG_PRINTF("pvr scanAll: y_sum=%d\n", y_sum);
        std :: cout << " 100." << std :: endl;

    }



    sum_up_resistance_all();

    return true;
}
#endif // COMMENTED OUT: scanAll_old

bool DesignGeometry::output(const std::string& path, const std::string& format)
{
    if (path.empty()) {
        LOG_ERROR("path is empty");
        return false;
    }

    if (format.empty()) {
        LOG_ERROR("format is empty");
        return false;
    }

    if (format != "dspf" && format != "spef") {
        LOG_ERROR_F("unsupported format: '%s'", format.c_str());
        return false;
    }

    output::ParasiticDataType type = (format == "dspf" ? output::DSPF : output::SPEF);

    auto o_path = std::filesystem::absolute(path).string();

    opd.setDataType(type);
    LOG_DEBUG_F("Writing result to: '%s' ...", o_path.c_str());
    opd.matchCaplings();
    opd.computeTotalCaps();
    opd.addConnectionNames();
    if(type == output::ParasiticDataType::SPEF) {
        opd.write2Spef(o_path);
    }
    else if(type == output::ParasiticDataType::DSPF) {
        opd.write2Dspf(o_path);
    }
    LOG_DEBUG("output writing is finished ...");

    return true;
}
