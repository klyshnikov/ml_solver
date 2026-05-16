#pragma once

#include <atomic>
#include <functional>
#include <optional>
#include <unordered_set>

#include "lefdeftools/lefdeftools.h"
#include "lefdeftools/layout_geometry.h"
#include "techprocess_description/process_description.h"
#include "pattern2d/conductorconf2d.h"
#include "liboutputs/output_data.h"

class ConductorConf2D;

struct TRecti_cond : public TRecti
{
    LGConductor * cond;
    TRecti_cond() : cond ( nullptr) { }
    TRecti_cond(const TRecti& r) : TRecti(r) { }
    TRecti_cond(const TRecti& r, LGConductor * cc) : TRecti(r), cond(cc) { }
    TRecti_cond(int l, int b,
                int r, int t, LGConductor * cc) : TRecti(l, b, r, t), cond(cc) { }
};

inline bool compareBottomRectCond (const TRecti_cond& trc1, const TRecti_cond& trc2)
{
    return (trc1.bottom < trc2.bottom);
}

inline bool compareLeftRectCond (const TRecti_cond& trc1, const TRecti_cond& trc2)
{
    return (trc1.left < trc2.left);
}

/**
 * @brief Детерминированный компаратор для TRecti_cond*
 * Сравнивает по координатам и net_id, а не по адресам указателей.
 */
struct TRectiCondPtrComparator
{
    bool operator()(const TRecti_cond* a, const TRecti_cond* b) const
    {
        if (!a || !b) return a < b;
        if (a->left != b->left) return a->left < b->left;
        if (a->bottom != b->bottom) return a->bottom < b->bottom;
        if (a->right != b->right) return a->right < b->right;
        if (a->top != b->top) return a->top < b->top;
        int net_a = (a->cond && a->cond->net) ? a->cond->net->id_ : -1;
        int net_b = (b->cond && b->cond->net) ? b->cond->net->id_ : -1;
        return net_a < net_b;
    }
};

/**
 * @brief Детерминированный компаратор для LGConductor*
 * Сравнивает по get_rect() и net_id.
 */
struct LGConductorPtrComparator
{
    bool operator()(const LGConductor* a, const LGConductor* b) const
    {
        if (!a || !b) return a < b;
        TRecti ra = a->get_rect(), rb = b->get_rect();
        if (ra.left != rb.left) return ra.left < rb.left;
        if (ra.bottom != rb.bottom) return ra.bottom < rb.bottom;
        if (ra.right != rb.right) return ra.right < rb.right;
        if (ra.top != rb.top) return ra.top < rb.top;
        return (a->net ? a->net->id_ : -1) < (b->net ? b->net->id_ : -1);
    }
};

/**
 * @brief Детерминированный компаратор для LGPinConnection*
 * Сравнивает по координатам x_, y_.
 */
struct LGPinConnectionPtrComparator
{
    bool operator()(const LGPinConnection* a, const LGPinConnection* b) const
    {
        if (!a || !b) return a < b;
        if (a->x_ != b->x_) return a->x_ < b->x_;
        return a->y_ < b->y_;
    }
};

/**
 * @brief Детерминированный компаратор для LGVia*
 * Сравнивает по координатам pt.
 */
struct LGViaPtrComparator
{
    bool operator()(const LGVia* a, const LGVia* b) const
    {
        if (!a || !b) return a < b;
        if (a->pt.x != b->pt.x) return a->pt.x < b->pt.x;
        return a->pt.y < b->pt.y;
    }
};

struct begends
{
    std :: set<TRecti_cond*, TRectiCondPtrComparator> begs;
    std :: set<TRecti_cond*, TRectiCondPtrComparator> ends;
};

struct layer_geometry
{
    int layer_num;

    std :: vector<int> Xs, Ys;
    std :: vector<int> * sl_coord,  * pr_coord;
    int coord_num ;
    std :: map<int, begends> x_coords;
    std :: map<int, begends> y_coords;
    std :: list<TRecti_cond*> tris;

    std :: vector<std :: set<LGConductor*, LGConductorPtrComparator> > status_line;
    std :: vector<drawn_conductor_piece2d> conductors;
    std :: vector<LGConductor*>  pt_conductors;
    bool change_profile;

    std :: map<int, begends> :: iterator cur_iter, cur_end;
    bool is_vertical;
    bool is_empty() const
    {
        return Xs.empty() || Ys.empty();
    }

    void addConductorWithCoord(const TRecti_cond& tri)
    {
        TRecti_cond * tt = new TRecti_cond(tri);
        tris.push_back(tt);

        x_coords[tri.left].begs.insert(tt);
        y_coords[tri.bottom].begs.insert(tt);
        x_coords[tri.right].ends.insert(tt);
        y_coords[tri.top].ends.insert(tt);
    }

    ~layer_geometry()
    {
        for(auto t : tris)
        {
            delete t;
        }
    }

    void start_coords_x()
    {
        cur_iter = x_coords.begin();
        coord_num = 0;
        cur_end = x_coords.end();
        status_line.clear();
        sl_coord = &Ys;
        pr_coord = &Xs;
        if(Ys.size() > 1)
        {
            status_line.resize(Ys.size() - 1);
            conductors.reserve(Ys.size() - 1);
            pt_conductors.reserve(Ys.size() - 1);
        }
        is_vertical = true;

    }

    void prepare_coord_arrays()
    {
        Xs.resize(x_coords.size());
        int i = 0;
        for(auto & x : x_coords)
            Xs[i++] = x.first;

        Ys.resize(y_coords.size());
        i = 0;
        for(auto & y : y_coords)
            Ys[i++] = y.first;
    }

    void start_coords_y()
    {
        cur_iter = y_coords.begin();
        coord_num = 0;
        cur_end = y_coords.end();
        status_line.clear();
        sl_coord = &Xs;
        pr_coord = &Ys;
        if(Xs.size() > 1)
        {
            status_line.resize(Xs.size() - 1);
            conductors.reserve(Xs.size() - 1);
            pt_conductors.reserve(Xs.size() - 1);
        }
        is_vertical = false;
    }

    bool fill_cond_from_segment(double X_beg, double X_end,
                                std :: vector<drawn_conductor_piece2d>& arr) const;

    void move_to_coord(int curCoord);

    void fill_conductors(const Def& df, int segments_size);

    int findlessorequalX(int xc) const;

    int findlessorequalY(int yc) const;

    int findgreaterorequalX(int xc) const;

    int findgreaterorequalY(int yc) const;

    int findY(int yc) const;
    int findX(int yc) const;

};

/**
 * @brief Назначение добавления проводника в геометрию
 * 
 * Управляет участием проводника в:
 * 1. Система связности (objects[], numbered_rects[]) - для соединений провод-провод
 * 2. Система field solver (m_layer_geometry[]) - для экстракции емкостей
 * 
 * Предыстория:
 * Геометрия пинов должна участвовать в связности (для соединения проводов с пинами),
 * но НЕ должна участвовать в field solver (чтобы избежать создания некорректных индексов
 * в BEM solver, которые приводят к краху SPEF writer).
 */
enum class ConductorPurpose {
    /**
     * @brief Проводник участвует И в связности, И в field solver
     * 
     * Использовать для:
     * - Обычных проводов из секции DEF NETS
     * - Via, соединяющих разные слои
     * - Любых проводников, представляющих реальную металлизацию
     * 
     * Это поведение ПО УМОЛЧАНИЮ - сохраняет обратную совместимость.
     */
    CONNECTIVITY_AND_FIELDSOLVER,
    
    /**
     * @brief Проводник участвует ТОЛЬКО в связности, НЕ в field solver
     * 
     * Использовать для:
     * - Геометрии пинов (портов пинов компонентов)
     * - Любой геометрии, требующей связности, но не влияющей на емкости
     * 
     * Эффект:
     * - Будет добавлен в objects[] и numbered_rects[] для поиска пересечений
     * - НЕ будет добавлен в m_layer_geometry[] для BEM solver
     * - Владение памятью передается в LGPinConnection::pin_wires
     */
    CONNECTIVITY_ONLY
};

class DesignGeometry
{

protected:
    const Def * def;
    const process * prc;
    std::optional<std::unordered_map<std::string, std::string>> optLayerMap_;

    std :: vector<LGVia*>           design_vias;
    std :: vector<LGWire*>          design_wires;
    std :: vector<PortPair>         segments;
    std :: vector<LGVirtualPin*>    virtual_pins;
    std :: vector<LGPinConnection*> connections;

    std :: map<PortPair, int>   segment_map;
    std::multimap<int,int>      segment2net;
    int num_unsegment_wires;
    int num_unsegment_vias;
    std :: map<const TConnection*, LGPinConnection*> pin_con_by_defcon;

    std :: unordered_map<int, std :: vector<TRecti_cond> > design_conductors_x;
    std :: unordered_map<int, std :: vector<TRecti_cond> > design_conductors_y;
    std :: map<int, std :: set<int>> all_geometry_x_; // соответствие координат и набора слоёв имеющих имеющих начало или конец фигуры в данной координате
    std :: map<int, std :: set<int>> all_geometry_y_; // соответствие координат и набора слоёв имеющих имеющих начало или конец фигуры в данной координате

    std :: map<const TNet *, std :: vector<LGPinConnection*> > net_pin_map;
    std :: map<std :: string, std :: map<PortPair, double>> computed_resistance;

    std :: vector<layer_geometry> m_layer_geometry;

    std::unique_ptr<ComputedCaps> cc;

    // std :: map<ConnectionPair, double> computed_resistance_cond;  // COMMENTED OUT: Only used in commented code
    bool   computeSimpleRes;

    output::Parasitic_Data opd;

    TNet * agressor_net;
    TRecti wireBoundary;
    int    halo;
    double haloD;
    // unsigned patCnt;  // COMMENTED OUT: Only used in construct_vertical_pattern2 and split_vertical_pattern

    std :: string    cwd;

    /**
     * @brief Набор ID цепей для расчёта паразитных параметров - R, C (используется в scanAll)
     * 
     * - Пустой set = режим ALL (вычисляем для всех цепей)
     * - Непустой set = режим SELECTIVE (вычисляем только для указанных цепей)
     */
    std::unordered_set<int> selectedNetsForCalc_;

    /**
     * @brief Вспомогательный класс для работы с process/tech/ICT
     */
    class TechHelper
    {
    private:
        DesignGeometry* parent_;

    public:
        TechHelper(DesignGeometry* parent) : parent_(parent) {}

        /**
         * @brief Получает имя tech слоя по имени LEF слоя через layerMap
         * 
         * Если маппинг не настроен (optLayerMap_ пустой), возвращает LEF имя напрямую.
         * Это позволяет работать без явного маппинга когда имена слоёв совпадают.
         * 
         * @param lefLayerName Имя слоя в LEF
         * @return Имя соответствующего tech слоя, LEF имя если маппинг не настроен,
         *         или пустая строка если маппинг настроен но слой не найден
         */
        std::string techLayerName(const std::string& lefLayerName) const noexcept;

        /**
         * @brief Получает индекс conductor layer по имени LEF слоя
         * 
         * @param lefLayerName Имя слоя в LEF
         * @return Индекс conductor layer в tech файле, или -1 если не найден
         */
        int conductorLayerIndex(const std::string& lefLayerName) const noexcept;

        /**
         * @brief Получает индекс conductor layer по индексу LEF слоя
         * 
         * @param lefLayerIndex Индекс слоя в LEF (layer->number())
         * @return Индекс conductor layer в tech файле, или -1 если не найден
         */
        int conductorLayerIndex(std::size_t lefLayerIndex) const noexcept;
    };

    TechHelper techHelper_;

public:
    DesignGeometry(const Def * pdef,
                   const process * pprc);

    void setLayerMap(const std::unordered_map<std::string, std::string>& lm) {
        optLayerMap_ = lm;
    }

    // Атомарный флаг отмены. Устанавливается из главного потока в true,
    // проверяется внутри scanAll на каждой итерации.
    std::atomic<bool> cancelRequested_{false};

    // Коллбэк прогресса: вызывается из рабочего потока на каждой итерации scanline.
    // Аргументы: done — число выполненных станций, total — общее число станций.
    // Не обращаться к UI напрямую — использовать Qt::QueuedConnection.
    std::function<void(long long done, long long total)> onProgress_;


    bool construct_geometry();
    bool construct_segments();

    const std :: vector<LGVirtualPin*>& get_virtual_pins() const
    {
        return virtual_pins;
    }

    const std :: vector<LGWire*>& get_design_wires() const { return design_wires; }
    const std :: vector<LGVia*>&  get_design_vias() const { return design_vias; }
    const TRecti& get_wire_boundary() const { return wireBoundary; }

    // bool get_net_connections(TNet * net);  // COMMENTED OUT: Debug function, not used
    void calculate_halo(LGConductor* cond);
    // bool sum_up_resistance(TNet * net);  // COMMENTED OUT: Used only in scan2
    // bool sum_up_resistance_all();  // COMMENTED OUT: Used only in scanAll_old
    bool walk_net_conductors(TNet * net);
    // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern (both disabled)
    // void save_vertical_pattern_to_xml(ConductorConf2D& cc2d, bool isX, int coord, int coord2, int winID, int winID2 = -1, int partNum = -1);
    //void save_pattern_to_xml(ConductorConf2D& cc2d, bool isX, int ln, int coord, int coord2, std::string descr, int delta, double cap);
    // void save_vertical_pattern_to_gnuplot(ConductorConf2D& cc2d, bool isX, int coord, int coord2, int winID, int winID2 = -1, int partNum = -1);
    // COMMENTED OUT: Used only in construct_vertical_pattern2 (which is used only in scan2)
    // void get_vertical_pattern_windows2(std::map<int, MetalProfile>& scanline,
    //                                    std::list<std::pair<TRecti, LGConductor*>>& agrConductors,
    //                                    std::vector<std::map<int, MetalProfile>>& pattern_windows,
    //                                    std::vector<std::pair<TRecti, LGConductor*>>& win_agr_nets_conductors,
    //                                    bool isX);
    // COMMENTED OUT: Used only in scan2
    // void construct_vertical_pattern2(std::map<int, MetalProfile>&                 lmp,
    //                                  std::list<std::pair<TRecti, LGConductor*>>&  agrConductors,
    //                                  TNet *                                       agrNet,
    //                                  bool                                         isX,
    //                                  int                                          dx,
    //                                  int                                          coord,
    //                                  bool                                         computeC);
    // int getTypeOfPattern(ConductorConf2D& cc2d);  // COMMENTED OUT: Used only in split_vertical_pattern
    // COMMENTED OUT: Used only in scanAll_old
    // void split_vertical_pattern(std::map<int, MetalProfile>& lmp,
    //                             int                          ccln,
    //                             int                          condNum,
    //                             LGConductor *                agrCond,
    //                             int                          low_agr,
    //                             int                          up_agr,
    //                             int                          patCenter,
    //                             int                          low,
    //                             int                          up,
    //                             bool                         isX,
    //                             int                          coord,
    //                             int                          delta,
    //                             bool                         computeC,
    //                             std::vector<double> *        parallelRes = 0,
    //                             int                          partNum = -1);
    // COMMENTED OUT: Used only in scanAll_old
    // void construct_vertical_pattern3(std::map<int, MetalProfile>& lmp,
    //                                  int                          currentConductorLayerNumber,
    //                                  bool                         isX,
    //                                  int                          coord,
    //                                  int                          delta,
    //                                  bool                         computeC);
    // void setIsVertical();  // COMMENTED OUT: Used only in scanAll_old
    // COMMENTED OUT: Used only in construct_vertical_pattern2 and split_vertical_pattern
    // void calculate_resistance(double                dLength, // scanline distance between 2 different patterns
    //                           LGConductor *         currCond,
    //                           bool                  isX,
    //                           int                   spacing,
    //                           std::vector<double> * parallelRes = 0,
    //                           int                   widthAgr    = 0);
    // void calculate_resistance_old(int dx, LGConductor* currCond, bool isX);  // COMMENTED OUT: Never used
    void calculate_resistance(LGConductor* currCond);
    // COMMENTED OUT: Used only in scan2
    // bool getWiresAndViasInBoundary(std::vector<LGWire*>& design_wires_inBoundary,
    //                                std::vector<LGVia*>&  design_vias_inBoundary);
    // COMMENTED OUT: Used only in scan2
    // bool not_in_halo(int lower,
    //                  int upper,
    //                  int layer_num,
    //                  std::list<std::pair<TRecti, LGConductor*>> & agrConductors,
    //                  bool isX);
    // COMMENTED OUT: Used only in scan2
    // void addViaConductorsToProfileMap(std::map<int, MetalProfile>&  lmp,
    //                                   const process*                prc,
    //                                   LGVia*                        v,
    //                                   int                           low,
    //                                   int                           up);
    // COMMENTED OUT: Used only in scan2
    // void removeViaConductorsFromProfileMap(std::map<int, MetalProfile>&  lmp,
    //                                        const process*                prc,
    //                                        LGVia*                        v);
    // COMMENTED OUT: Used only in scan2
    // bool findCondRectAndAdd(std::list<std::pair<TRecti, LGConductor*>>& condRects,
    //                         LGConductor*                                c,
    //                         int                                         coord,
    //                         bool                                        isX);
    // COMMENTED OUT: Used only in scan2
    // bool findCondRectAndDelete(std::list<std::pair<TRecti, LGConductor*>>& condRects,
    //                            LGConductor* c,
    //                            int coord,
    //                            bool isX);

    #if 0
    // bool scan2(std::vector<TNet*> net, bool computeC);  // COMMENTED OUT: Old implementation
    // bool scan2(const std::string& netName, bool computeC);  // COMMENTED OUT: Old implementation
    #endif // COMMENTED OUT: scan2

    // Подсчитывает точное суммарное число итераций (станций) scanAll без выполнения самого алгоритма.
    // Стоимость: sort+unique по Xs/Ys для каждой пары (ln, dir) — пренебрежимо мала по сравнению с scanAll.
    // Используется для точного отображения прогресса 0..100%.
    long long countScanAllStations() const;
    bool scanAll(bool computeC, const std::vector<std::string>& netPatternsForCapacitance = std::vector<std::string>());

    bool output(const std::string& path, const std::string& format);

    const Def * get_def() { return def; }
    ComputedCaps* getComputedCaps() {return cc.get();}

    std::string getNetNameBySegId(int id) const;

    void matchCaplings();

protected:
    void addConductorWithCoord(const TRecti_cond& tri, int layer, ConductorPurpose purpose = ConductorPurpose::CONNECTIVITY_AND_FIELDSOLVER);
    bool DoNetGeometry(const TNet * net);
    bool construct_segments_net(const TNet * net);
    void clear();
    void aggregateSegmentResistances();

    // Заполняет netsForCapacitanceCalc_ по списку паттернов имён сетей.
    // Возвращает false если паттерны заданы, но ни одна сеть не найдена.
    bool prepareNetScope(const std::vector<std::string>& netPatterns);

    #if 0
        // bool scanAll_old(bool computeC, const std::vector<std::string>& netNames = std::vector<std::string>());  // COMMENTED OUT: Old implementation
    #endif // COMMENTED OUT: scanAll_old

public:
    ~DesignGeometry();
    bool compute_NetRFS(const TNet * net);
    bool compute_NetRFS(const std::string& netName);

};
