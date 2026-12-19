#include <elem/AudioBufferResource.h>
#include <elem/Runtime.h>
#include <cassert>

int main() {
    elem::SharedResourceMap bank;
    bank.add("pad", std::make_shared<elem::AudioBufferResource>(1, 8));
    bank.add("preview", std::make_shared<elem::AudioBufferResource>(1, 8));
    auto voice = bank.get("preview");
    voice->getChannelData(0).data()[0] = 0.5f;
    bank.remove("preview");
    assert(!bank.has("preview") && bank.has("pad"));
    assert(voice->getChannelData(0).data()[0] == 0.5f);
    assert(bank.add("preview", std::make_shared<elem::AudioBufferResource>(1, 8)));
    assert(bank.get("preview") != voice);
}
