#include "fl/protocol.hpp"
namespace fl
{
namespace
{
template <class T> void Put(std::vector<BYTE> &b, T v)
{
    for (size_t k = 0; k < sizeof(T); k++)
        b.push_back(static_cast<BYTE>(v >> (k * 8)));
}
template <class T> T Get(std::span<const BYTE> b, size_t &offset)
{
    if (offset + sizeof(T) > b.size())
        throw std::runtime_error("ipc.truncated");
    T v = 0;
    for (size_t k = 0; k < sizeof(T); k++)
        v |= static_cast<T>(b[offset++]) << (k * 8);
    return v;
}
bool Terminal(AuthState s)
{
    return s == AuthState::Completed || s == AuthState::Failed || s == AuthState::Cancelled ||
           s == AuthState::TimedOut;
}
} // namespace
std::vector<BYTE> Encode(const Envelope &e)
{
    if (e.payload.size() > MaxPayload)
        throw std::runtime_error("ipc.tooLarge");
    std::vector<BYTE> b;
    Put<uint32_t>(b, 0x33474c46);
    Put<uint16_t>(b, 1);
    Put<uint16_t>(b, static_cast<uint16_t>(e.type));
    Put<uint32_t>(b, static_cast<uint32_t>(e.payload.size()));
    Put(b, e.request);
    Put(b, e.attempt);
    Put(b, e.session);
    b.insert(b.end(), e.payload.begin(), e.payload.end());
    return b;
}
Envelope Decode(std::span<const BYTE> b)
{
    size_t o = 0;
    if (Get<uint32_t>(b, o) != 0x33474c46 || Get<uint16_t>(b, o) != 1)
        throw std::runtime_error("ipc.version");
    auto t = Get<uint16_t>(b, o);
    if (t < 1 || t > static_cast<uint16_t>(Message::ClaimAutomaticAttempt))
        throw std::runtime_error("ipc.type");
    auto n = Get<uint32_t>(b, o);
    if (n > MaxPayload || b.size() != 32ull + n)
        throw std::runtime_error("ipc.length");
    Envelope e;
    e.type = static_cast<Message>(t);
    e.request = Get<uint64_t>(b, o);
    e.attempt = Get<uint64_t>(b, o);
    e.session = Get<uint32_t>(b, o);
    e.payload.assign(b.begin() + o, b.end());
    return e;
}
Json Body(const Envelope &e)
{
    return Json::parse(e.payload.begin(), e.payload.end());
}
void SetBody(Envelope &e, const Json &j)
{
    auto s = j.dump();
    e.payload.assign(s.begin(), s.end());
    SecureZeroMemory(s.data(), s.size());
}
void Attempt::Begin(uint64_t id, uint32_t session)
{
    if (!id || (!Terminal(state_) && state_ != AuthState::Idle))
        throw std::runtime_error("auth.busy");
    id_ = id;
    session_ = session;
    state_ = AuthState::Preparing;
}
bool Attempt::Transition(uint64_t id, uint32_t session, AuthState next)
{
    if (id != id_ || session != session_ || Terminal(state_))
        return false;
    bool allowed = next == AuthState::Failed || next == AuthState::Cancelled || next == AuthState::TimedOut;
    allowed |= (state_ == AuthState::Preparing && next == AuthState::Capturing) ||
               (state_ == AuthState::Capturing && next == AuthState::Verifying) ||
               (state_ == AuthState::Verifying && next == AuthState::ReadyToSubmit) ||
               (state_ == AuthState::ReadyToSubmit && next == AuthState::Submitted) ||
               (state_ == AuthState::Submitted && next == AuthState::Completed);
    if (allowed)
        state_ = next;
    return allowed;
}
} // namespace fl
