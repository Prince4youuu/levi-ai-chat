// Mystic Suite - every Mystic mod in ONE pack. Each mod keeps its own folder for settings.
#include <jni.h>

#include <filesystem>
#include <string>
#include <vector>

#include <pl/Mod.hpp>

bool suite_aichat_load(pl::mod::ModContext &);
bool suite_aichat_enable(pl::mod::ModContext &);
bool suite_aichat_disable(pl::mod::ModContext &);
bool suite_aichat_unload(pl::mod::ModContext &);
bool suite_buddy_load(pl::mod::ModContext &);
bool suite_buddy_enable(pl::mod::ModContext &);
bool suite_buddy_disable(pl::mod::ModContext &);
bool suite_buddy_unload(pl::mod::ModContext &);
bool suite_chatroom_load(pl::mod::ModContext &);
bool suite_chatroom_enable(pl::mod::ModContext &);
bool suite_chatroom_disable(pl::mod::ModContext &);
bool suite_chatroom_unload(pl::mod::ModContext &);
bool suite_imagine_load(pl::mod::ModContext &);
bool suite_imagine_enable(pl::mod::ModContext &);
bool suite_imagine_disable(pl::mod::ModContext &);
bool suite_imagine_unload(pl::mod::ModContext &);
bool suite_reply_load(pl::mod::ModContext &);
bool suite_reply_enable(pl::mod::ModContext &);
bool suite_reply_disable(pl::mod::ModContext &);
bool suite_reply_unload(pl::mod::ModContext &);
bool suite_tutor_load(pl::mod::ModContext &);
bool suite_tutor_enable(pl::mod::ModContext &);
bool suite_tutor_disable(pl::mod::ModContext &);
bool suite_tutor_unload(pl::mod::ModContext &);

namespace {

struct Part {
  const char *key;
  bool (*load)(pl::mod::ModContext &);
  bool (*enable)(pl::mod::ModContext &);
  bool (*disable)(pl::mod::ModContext &);
  bool (*unload)(pl::mod::ModContext &);
};

const Part kParts[] = {
    {"aichat", suite_aichat_load, suite_aichat_enable, suite_aichat_disable, suite_aichat_unload},
    {"buddy", suite_buddy_load, suite_buddy_enable, suite_buddy_disable, suite_buddy_unload},
    {"chatroom", suite_chatroom_load, suite_chatroom_enable, suite_chatroom_disable, suite_chatroom_unload},
    {"imagine", suite_imagine_load, suite_imagine_enable, suite_imagine_disable, suite_imagine_unload},
    {"reply", suite_reply_load, suite_reply_enable, suite_reply_disable, suite_reply_unload},
    {"tutor", suite_tutor_load, suite_tutor_enable, suite_tutor_disable, suite_tutor_unload}};

} // namespace

class SuiteMod {
public:
  bool load(pl::mod::ModContext &ctx) {
    mCtx.clear();
    bool any = false;
    for (const Part &p : kParts) {
      pl::mod::ModInfo info = ctx.info();
      info.modRootPath = ctx.modRootPath() / "parts" / p.key;
      mCtx.push_back(std::make_unique<pl::mod::ModContext>(ctx.javaVm(), info));
      try { any = p.load(*mCtx.back()) || any; } catch (...) {}
    }
    return any;
  }
  bool enable(pl::mod::ModContext &) {
    for (size_t i = 0; i < mCtx.size(); ++i) try { kParts[i].enable(*mCtx[i]); } catch (...) {}
    return true;
  }
  bool disable(pl::mod::ModContext &) {
    for (size_t i = 0; i < mCtx.size(); ++i) try { kParts[i].disable(*mCtx[i]); } catch (...) {}
    return true;
  }
  bool unload(pl::mod::ModContext &) {
    for (size_t i = mCtx.size(); i-- > 0;) try { kParts[i].unload(*mCtx[i]); } catch (...) {}
    mCtx.clear();
    return true;
  }

private:
  std::vector<std::unique_ptr<pl::mod::ModContext>> mCtx;
};

namespace {
SuiteMod g_mod;
}
PL_REGISTER_MOD(SuiteMod, g_mod)
