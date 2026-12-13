// QNX 移植垫片：bvar 最小替代实现
//
// 为什么要这个文件：
//   bthread 的调度核心（TaskControl / TaskGroup / stack / key）在构造时会注册 bvar
//   指标（worker 数、bthread 数、CPU 时间、pending 延迟分布等）。bvar 是一套完整
//   的"监控变量 + 采样 + /vars 导出"框架，与调度能力本身无关，移植它会把范围扩大
//   数倍。企划书 3.3 节给出的对策是"最小化移植或桩替换"，这里采用**桩替换**。
//
// 兼容范围（只实现 Phase 2/3 用到的 API）：
//   bvar::Variable           —— 名字容器，expose/hide 为空操作
//   bvar::Adder<T>           —— 原子累加器，operator<< 累加、get_value 取值（语义完整）
//   bvar::PassiveStatus<T>   —— 取值回调；对 std::string 特化（回调写 ostream）
//   bvar::PerSecond<StatusT> —— 每秒速率；桩实现只保留 get_value 接口
//   bvar::LatencyRecorder    —— 延迟记录；桩实现只保留 operator<< 接口
//
// 行为差异（必须在文档中明示）：
//   不会把任何指标注册到全局 /vars，也不会被 dump 出来；计数器本身的加减、取值
//   是准确的，因此不影响 bthread 的调度逻辑（bthread 只用它们做观测）。
#ifndef QNX_BVAR_SHIM_H
#define QNX_BVAR_SHIM_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <sstream>
#include <string>
#include <type_traits>

namespace bvar {

// 所有 bvar 对象的基类：只保留"名字"与 expose/hide 接口。
class Variable {
public:
    Variable() {}
    explicit Variable(const std::string& name) : _name(name) {}
    Variable(const std::string& name, const std::string& tag)
        : _name(tag.empty() ? name : name + "_" + tag) {}
    virtual ~Variable() {}

    // 真 bvar 返回 0 表示注册成功；桩实现总是成功。
    int expose(const std::string& name) {
        _name = name;
        return 0;
    }
    int expose(const std::string& prefix, const std::string& name) {
        _name = prefix.empty() ? name : prefix + "_" + name;
        return 0;
    }
    int expose_as(const std::string& prefix, const std::string& name) {
        return expose(prefix, name);
    }
    void hide() {}
    const std::string& name() const { return _name; }

    // bthread 通过 std::ostream 打印状态（如 print_rq_sizes），保留虚接口。
    virtual void describe(std::ostream& /*os*/, bool /*quote_string*/) const {}

private:
    std::string _name;
};

// ---------------------------------------------------------------------------
// Adder<T>：线程安全累加器（bthread 用它统计 worker 数 / bthread 数）
// ---------------------------------------------------------------------------
template <typename T>
class Adder : public Variable {
    static_assert(std::is_integral<T>::value,
                  "bvar shim: Adder only supports integral types");
public:
    Adder() : _value(0) {}
    explicit Adder(const std::string& name) : Variable(name), _value(0) {}
    Adder(const std::string& name, const std::string& tag)
        : Variable(name, tag), _value(0) {}

    // 与真 bvar 一致：var << 1 / var << -1
    Adder& operator<<(T v) {
        _value.fetch_add(v, std::memory_order_relaxed);
        return *this;
    }
    Adder& operator+=(T v) { return (*this) << v; }
    void reset(T v = 0) { _value.store(v, std::memory_order_relaxed); }
    T get_value() const { return _value.load(std::memory_order_relaxed); }

private:
    std::atomic<T> _value;
};

// ---------------------------------------------------------------------------
// PassiveStatus<T>：被动取值（每次 get_value 都调用回调）
// ---------------------------------------------------------------------------
template <typename Tp>
class PassiveStatus : public Variable {
public:
    PassiveStatus(Tp (*getfn)(void*), void* arg)
        : _getfn(getfn), _arg(arg) {}
    PassiveStatus(const std::string& name, Tp (*getfn)(void*), void* arg)
        : Variable(name), _getfn(getfn), _arg(arg) {}
    PassiveStatus(const std::string& prefix, const std::string& name,
                  Tp (*getfn)(void*), void* arg)
        : Variable(prefix, name), _getfn(getfn), _arg(arg) {}

    Tp get_value() const { return _getfn ? _getfn(_arg) : Tp(); }

    void describe(std::ostream& os, bool quote_string) const override {
        if (quote_string) {
            os << '"';
        }
        os << get_value();
        if (quote_string) {
            os << '"';
        }
    }

private:
    Tp (*_getfn)(void*);
    void* _arg;
};

// std::string 特化：回调写成 "往 ostream 打印"，与上游一致。
template <>
class PassiveStatus<std::string> : public Variable {
public:
    PassiveStatus(void (*print)(std::ostream&, void*), void* arg)
        : _print(print), _arg(arg) {}
    PassiveStatus(const std::string& name, void (*print)(std::ostream&, void*),
                  void* arg)
        : Variable(name), _print(print), _arg(arg) {}
    PassiveStatus(const std::string& prefix, const std::string& name,
                  void (*print)(std::ostream&, void*), void* arg)
        : Variable(prefix, name), _print(print), _arg(arg) {}

    std::string get_value() const {
        std::ostringstream oss;
        if (_print) {
            _print(oss, _arg);
        }
        return oss.str();
    }

    void describe(std::ostream& os, bool quote_string) const override {
        if (quote_string) {
            os << '"';
        }
        if (_print) {
            _print(os, _arg);
        }
        if (quote_string) {
            os << '"';
        }
    }

private:
    void (*_print)(std::ostream&, void*);
    void* _arg;
};

// ---------------------------------------------------------------------------
// PerSecond<StatusT>：每秒速率（bthread 用它暴露 worker CPU 使用率）
// 桩实现只保证构造/取值接口可用，速率恒为 0。
// ---------------------------------------------------------------------------
template <typename StatusT>
class PerSecond : public Variable {
public:
    PerSecond(const std::string& name, StatusT* status, int /*window*/)
        : Variable(name), _status(status) {}
    PerSecond(const std::string& name, const std::string& tag,
              StatusT* status, int /*window*/)
        : Variable(name, tag), _status(status) {}
    PerSecond(StatusT* status, int /*window*/ = 1)
        : _status(status) {}

    double get_value() const { return 0.0; }

private:
    StatusT* _status;
};

// ---------------------------------------------------------------------------
// LatencyRecorder：延迟分布记录
// 桩实现：operator<< 丢弃样本，不统计分位值。
// ---------------------------------------------------------------------------
class LatencyRecorder : public Variable {
public:
    LatencyRecorder() {}
    explicit LatencyRecorder(const std::string& name) : Variable(name) {}
    LatencyRecorder(const std::string& name, const std::string& tag)
        : Variable(name, tag) {}

    LatencyRecorder& operator<<(int64_t /*latency_us*/) { return *this; }
    int64_t get_value() const { return 0; }
};

// ---------------------------------------------------------------------------
// DisplaySamplingRatio：展示 bvar::Collector 的当前采样率
// 上游签名是 (const char* name, const CollectorSpeedLimit*)，桩实现只需要
// 能被构造出来（mutex.cpp 的 ContentionProfilerStart 里用）。
// ---------------------------------------------------------------------------
class CollectorSpeedLimit;

class DisplaySamplingRatio : public Variable {
public:
    DisplaySamplingRatio(const char* name, const CollectorSpeedLimit* /*sl*/)
        : Variable(name == nullptr ? std::string() : std::string(name)) {}
};

}  // namespace bvar

#endif  // QNX_BVAR_SHIM_H
