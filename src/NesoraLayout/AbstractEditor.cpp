// SPDX-License-Identifier: MIT
#include "AbstractEditor.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace {
using Json = AbstractEditor::Json;
// Mouth banks come first. Each maps to the nasal bank at the same index.
constexpr const char* formantBanks[] = {"u", "i", "A", "a", "m", "n"};
constexpr const char* nasalPartners[] = {"m", "m", "n", "n"};
constexpr auto mouthCount = std::size(nasalPartners);
constexpr const char* sibilants[] = {"s", "sh"};
constexpr double frequencyLimit = 23999.0;

const Json* Member(const Json& object, const char* key)
{
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

double Number(const Json& object, const char* key,
              double fallback = std::numeric_limits<double>::quiet_NaN())
{
    const auto* value = Member(object, key);
    if (!value) return fallback;
    return value->is_number() ? value->get<double>() : std::numeric_limits<double>::quiet_NaN();
}

const Json* ArrayMember(const Json& object, const char* key)
{
    const auto* array = Member(object, key);
    return array && array->is_array() ? array : nullptr;
}

const Json* Volumes(const Json& consonants, const char* key)
{
    const auto* consonant = Member(consonants, key);
    return consonant ? ArrayMember(*consonant, "volumes") : nullptr;
}

bool OrderedFrequencies(const Json& bank)
{
    double previous = 0;
    for (const auto& peak : bank) {
        const double frequency = Number(peak, "frequency");
        if (!(frequency > previous && frequency <= frequencyLimit)) return false;
        previous = frequency;
    }
    return true;
}

double BandWeight(double frequency, double center, double spread)
{
    const double distance = std::log2(frequency / center) / spread;
    return std::exp(-0.5 * distance * distance);
}

double Blend(double value, double target, double amount)
{
    return (1 - amount) * value + amount * target;
}

double Semitones(double offset)
{
    return std::exp2(offset / 12);
}

// J09: offset each mouth bank in log frequency around the original per-peak mean.
// Limit both axes together so a peak cannot cross its neighbors or the frequency limit.
void ApplyVowelContrast(Json& formants, const Json& baseline,
                        const std::array<double, 2>& positions)
{
    std::array<std::array<double, 2>, mouthCount> offsets{};
    for (std::size_t peak = 0; peak < positions.size(); ++peak) {
        if (positions[peak] == 0) continue;
        double mean = 0;
        for (std::size_t bank = 0; bank < mouthCount; ++bank) {
            offsets[bank][peak] = std::log2(Number(baseline.at(formantBanks[bank])[peak], "frequency"));
            mean += offsets[bank][peak] / mouthCount;
        }
        for (auto& bank : offsets)
            bank[peak] = 0.35 * positions[peak] * (bank[peak] - mean);
    }

    const double maxFrequency = std::log2(frequencyLimit);
    const double minFrequency = std::log2(std::numeric_limits<double>::denorm_min());
    double scale = 1;
    for (std::size_t bank = 0; bank < mouthCount; ++bank) {
        const auto& peaks = formants.at(formantBanks[bank]);
        double previous = minFrequency;
        double previousOffset = 0;
        for (std::size_t peak = 0; peak < std::min<std::size_t>(peaks.size(), 3); ++peak) {
            const double frequency = std::log2(Number(peaks[peak], "frequency"));
            const double offset = peak < positions.size() ? offsets[bank][peak] : 0;
            if (offset > 0)
                scale = std::min(scale, (maxFrequency - frequency) / offset);
            if (offset < previousOffset)
                scale = std::min(scale, 0.99 * (frequency - previous) / (previousOffset - offset));
            previous = frequency;
            previousOffset = offset;
        }
    }

    if (scale <= 0) return;
    for (std::size_t bank = 0; bank < mouthCount; ++bank) {
        auto& peaks = formants.at(formantBanks[bank]);
        for (std::size_t peak = 0; peak < std::min(peaks.size(), positions.size()); ++peak) {
            const double offset = scale * offsets[bank][peak];
            if (offset != 0)
                peaks[peak]["frequency"] = Number(peaks[peak], "frequency") * std::exp2(offset);
        }
    }
}
}

AbstractEditor::AbstractEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                               std::function<void(const Json&)> preview)
    : wxPanel(parent), data_(data), changed_(std::move(changed))
{
    controls_ = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL);
    controls_->SetScrollRate(0, FromDIP(12));
    auto* sections = new wxBoxSizer(wxVERTICAL);
    auto addSection = [&](const wxString& title) {
        auto* box = new wxStaticBoxSizer(wxVERTICAL, controls_, title);
        auto* rows = new wxFlexGridSizer(4, FromDIP(5), FromDIP(10));
        rows->AddGrowableCol(2);
        box->Add(rows, 0, wxEXPAND | wxALL, FromDIP(6));
        sections->Add(box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
        return std::make_pair(box->GetStaticBox(), rows);
    };
    auto addSlider = [&](const auto& section, Control control, const wxString& name,
                         const wxString& low, const wxString& high, const wxString& tip) {
        const auto [parent, rows] = section;
        auto addLabel = [&](const wxString& text, int flags) {
            auto* label = new wxStaticText(parent, wxID_ANY, text);
            label->SetToolTip(tip);
            rows->Add(label, 0, wxALIGN_CENTER_VERTICAL | flags);
        };
        addLabel(name, 0);
        addLabel(low, wxALIGN_RIGHT);
        auto* slider = new wxSlider(parent, wxID_ANY, 0, control == Nasality ? 0 : -100, 100);
        slider->SetName(name);
        slider->SetToolTip(tip);
        slider->SetPageSize(10);
        sliders_[control] = slider;
        rows->Add(slider, 1, wxEXPAND);
        addLabel(high, 0);
        slider->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { Apply(); });
    };

    const auto general = addSection(wxS("声全体"));
    addSlider(general, Resonance, wxS("響きの高さ"), wxS("低い"), wxS("高い"),
              wxS("声の音程を保ちながら、響く周波数を全体で上下させます。"));
    addSlider(general, Brightness, wxS("明るさ"), wxS("落ち着いた"), wxS("明るい"),
              wxS("高い帯域の響きを広く強めたり、弱めたりします。"));
    addSlider(general, Breath, wxS("息の混ざり"), wxS("澄んだ"), wxS("息まじり"),
              wxS("母音と「ん」で、声に混ざる息の量を変えます。"));
    addSlider(general, Pitch, wxS("声の高さ"), wxS("低い"), wxS("高い"),
              wxS("平均音程を半音単位で上下させます。下のチェックを入れると動かせます。"));
    matchPitch_ = new wxCheckBox(general.first, wxID_ANY, wxS("平均音程を声の設定に合わせる"));
    matchPitch_->SetToolTip(wxS("読み上げの平均音程を、この声の基本周波数に合わせます。"));
    general.second->AddSpacer(1);
    general.second->AddSpacer(1);
    general.second->Add(matchPitch_, 0, wxALIGN_CENTER_VERTICAL);
    general.second->AddSpacer(1);
    matchPitch_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        const bool match = matchPitch_->GetValue();
        sliders_[Pitch]->Enable(match);
        if (!match) sliders_[Pitch]->SetValue(0);
        Apply();
    });
    addSlider(general, Intonation, wxS("抑揚"), wxS("平ら"), wxS("起伏が大きい"),
              wxS("文章の平均音程を保ちながら、音程の上がり下がりを伸び縮みさせます。"));

    const auto vowels = addSection(wxS("母音の響き"));
    addSlider(vowels, VowelCore, wxS("母音の芯"), wxS("控えめ"), wxS("くっきり"),
              wxS("母音の中域（3.4 kHz付近）の響きを調整します。「えー」「あー」で比べられます。"));
    addSlider(vowels, VowelSheen, wxS("高域の艶"), wxS("控えめ"), wxS("艶やか"),
              wxS("母音の高域（8 kHz付近）の響きを調整します。「母音の芯」と組み合わせられます。"));
    addSlider(vowels, VowelContrast1, wxS("母音の描き分け（低い山）"), wxS("近づける"), wxS("差を広げる"),
              wxS("母音ごとに違う一番低い共鳴の位置を、互いに近づけたり離したりします。"));
    addSlider(vowels, VowelContrast2, wxS("母音の描き分け（次の山）"), wxS("近づける"), wxS("差を広げる"),
              wxS("母音ごとに違う二番目の共鳴の位置を、互いに近づけたり離したりします。"));
    addSlider(vowels, Nasality, wxS("鼻に抜ける響き"), wxS("元の響き"), wxS("鼻に抜ける"),
              wxS("母音の響きを「ん」に使う響きに少し近づけます。「あー」と「んー」で比べられます。"));

    const auto consonants = addSection(wxS("子音"));
    addSlider(consonants, Sibilance, wxS("サ行の強さ"), wxS("控えめ"), wxS("くっきり"),
              wxS("「さ」と「し」の系列をまとめて強めたり、弱めたりします。"));
    addSlider(consonants, SibilanceBalance, wxS("「さ」と「し」のバランス"), wxS("「し」寄り"), wxS("「さ」寄り"),
              wxS("サ行の中で「さ」の系列と「し」の系列の強さを振り分けます。「笹」「獅子」で比べられます。"));
    controls_->SetSizer(sections);

    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    auto* original = new wxButton(this, wxID_ANY, wxS("調整前の声を試聴"));
    reset_ = new wxButton(this, wxID_ANY, wxS("調整を戻す"));
    original->SetToolTip(wxS("下に入力した文章を、抽象編集タブを開いた時点の声で読み上げます。"));
    reset_->SetToolTip(wxS("このタブのつまみとチェックを、開いた時点の状態に戻します。"));
    buttons->Add(original, 0, wxRIGHT, FromDIP(8));
    buttons->Add(reset_);
    original->Bind(wxEVT_BUTTON, [this, preview = std::move(preview)](wxCommandEvent&) { preview(baseline_); });
    reset_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        data_ = baseline_;
        BeginEditing();
        changed_();
    });

    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("調整前の位置は、両方向のつまみは中央、「鼻に抜ける響き」は左端です。")),
                0, wxEXPAND | wxALL, FromDIP(8));
    layout->Add(buttons, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    layout->Add(controls_, 1, wxEXPAND);
    status_ = new wxStaticText(controls_, wxID_ANY, {});
    sections->Add(status_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    SetSizer(layout);
}

void AbstractEditor::BeginEditing()
{
    baseline_ = data_;
    for (std::size_t i = 0; i < sliders_.size(); ++i) {
        sliders_[i]->SetRange(i == Nasality ? 0 : -100, 100);
        sliders_[i]->SetValue(0);
    }

    bool foundFormants = false;
    bool validFrequencies = true;
    bool validWidths = true;
    bool validHeights = true;
    double highest = 0;
    double widest = 0;
    if (const auto* formants = Member(baseline_, "formants")) {
        for (auto key : formantBanks) {
            const auto* bank = Member(*formants, key);
            if (!bank || !bank->is_array()) continue;
            for (const auto& peak : *bank) {
                foundFormants = true;
                const double frequency = Number(peak, "frequency");
                const double width = Number(peak, "width");
                validFrequencies &= std::isfinite(frequency) && frequency > 0;
                validWidths &= std::isfinite(width) && width * Semitones(-2) > 0;
                validHeights &= std::isfinite(Number(peak, "intencity") * 1.06);
                highest = std::max(highest, frequency);
                widest = std::max(widest, width);
            }
        }
    }
    resonanceLimit_ = Semitones(2);
    if (highest > 0) resonanceLimit_ = std::clamp(frequencyLimit / highest, 1., resonanceLimit_);
    if (widest > std::numeric_limits<double>::max() / resonanceLimit_)
        resonanceLimit_ = std::numeric_limits<double>::max() / widest;
    sliders_[Resonance]->Enable(foundFormants && validFrequencies && validWidths);
    sliders_[Brightness]->Enable(foundFormants && validFrequencies && validHeights);
    if (resonanceLimit_ == 1.) sliders_[Resonance]->SetMax(0);

    bool contrast1 = true;
    bool contrast2 = true;
    bool nasality = true;
    bool hasVowelPeaks = false;
    bool validVowelHeights = true;
    if (const auto* formants = Member(baseline_, "formants")) {
        for (std::size_t i = 0; i < mouthCount; ++i) {
            const auto* mouth = ArrayMember(*formants, formantBanks[i]);
            const auto* nasal = ArrayMember(*formants, nasalPartners[i]);
            const bool ordered = mouth && OrderedFrequencies(*mouth);
            contrast1 &= ordered && !mouth->empty();
            contrast2 &= ordered && mouth->size() >= 2;

            const bool paired = ordered && nasal && !mouth->empty() &&
                                mouth->size() == nasal->size() && OrderedFrequencies(*nasal);
            nasality &= paired;
            if (!mouth) continue;
            for (std::size_t peak = 0; peak < mouth->size(); ++peak) {
                hasVowelPeaks = true;
                const auto& source = (*mouth)[peak];
                const double height = Number(source, "intencity");
                const double frequency = Number(source, "frequency");
                validVowelHeights &= std::isfinite(height) && std::isfinite(frequency) && frequency > 0;
                if (paired) {
                    const auto& target = (*nasal)[peak];
                    const double sourceWidth = Number(source, "width");
                    const double targetWidth = Number(target, "width");
                    nasality &= std::isfinite(height) && std::isfinite(Number(target, "intencity")) &&
                                std::isfinite(sourceWidth) && sourceWidth > 0 &&
                                std::isfinite(targetWidth) && targetWidth > 0;
                }
            }
        }
    } else {
        contrast1 = contrast2 = nasality = false;
    }
    sliders_[VowelContrast1]->Enable(contrast1);
    sliders_[VowelContrast2]->Enable(contrast2);
    sliders_[Nasality]->Enable(nasality);
    sliders_[VowelCore]->Enable(hasVowelPeaks && validVowelHeights);
    sliders_[VowelSheen]->Enable(hasVowelPeaks && validVowelHeights);

    const double breath = Number(baseline_, "fricative");
    sliders_[Breath]->Enable(breath >= 0 && breath <= 1);
    const double pitch = Number(baseline_, "f0");
    const bool validPitch = pitch * Semitones(-4) > 0 && std::isfinite(pitch * Semitones(4));
    const auto* match = Member(baseline_, "matchVoiceF0");
    const bool matchValid = !match || match->is_boolean();
    matchPitch_->SetValue(match && *match == true);
    matchPitch_->Enable(validPitch && matchValid);
    sliders_[Pitch]->Enable(matchPitch_->IsThisEnabled() && matchPitch_->GetValue());
    const double intonation = Number(baseline_, "intonationScale", 1.0);
    sliders_[Intonation]->Enable(std::isfinite(intonation) && intonation >= 0);

    int volumeTracks = 0;
    bool validVolumes = true;
    if (const auto* consonants = Member(baseline_, "consonants")) {
        for (auto key : sibilants) {
            const auto* volumes = Volumes(*consonants, key);
            if (!volumes || volumes->empty()) continue;
            ++volumeTracks;
            for (const auto& point : *volumes)
                validVolumes &= std::isfinite(Number(point, "value") * std::pow(10., 5. / 20));
        }
    }
    sliders_[Sibilance]->Enable(volumeTracks > 0 && validVolumes);
    sliders_[SibilanceBalance]->Enable(volumeTracks == 2 && validVolumes);

    wxString unavailable;
    for (std::size_t i = 0; i < sliders_.size(); ++i) {
        if (!(i == Pitch ? matchPitch_->IsThisEnabled() : sliders_[i]->IsThisEnabled())) {
            if (!unavailable.empty()) unavailable += wxS("、");
            unavailable += sliders_[i]->GetName();
        }
    }
    wxString status;
    if (!unavailable.empty())
        status = wxS("設定値がないか範囲外の項目　") + unavailable;
    if (sliders_[Resonance]->IsThisEnabled() && resonanceLimit_ < Semitones(2)) {
        if (!status.empty()) status += "\n";
        status += wxS("響きの高さは、元の周波数に応じて上方向の範囲が制限されています。");
    }
    status_->SetLabel(status);
    status_->Show(!status.empty());
    status_->Wrap(FromDIP(460));
    reset_->Disable();
    controls_->Layout();
    controls_->FitInside();
}

double AbstractEditor::Position(Control control) const
{
    return sliders_[control]->IsThisEnabled() ? sliders_[control]->GetValue() / 100. : 0;
}

void AbstractEditor::ApplyVowels(Json& adjusted) const
{
    const double resonance = Position(Resonance);
    const double brightness = Position(Brightness);
    const double core = Position(VowelCore);
    const double sheen = Position(VowelSheen);
    const double nasalMix = 0.20 * Position(Nasality);
    const std::array<double, 2> contrast = {Position(VowelContrast1), Position(VowelContrast2)};
    if (resonance == 0 && brightness == 0 && core == 0 && sheen == 0 &&
        nasalMix == 0 && contrast[0] == 0 && contrast[1] == 0) return;

    const auto& baseline = baseline_.at("formants");
    auto& formants = adjusted.at("formants");
    // J14: blend matched peaks from the original mouth and nasal banks.
    if (nasalMix != 0) {
        for (std::size_t i = 0; i < mouthCount; ++i) {
            auto& mouth = formants.at(formantBanks[i]);
            const auto& nasal = baseline.at(nasalPartners[i]);
            for (std::size_t peak = 0; peak < mouth.size(); ++peak) {
                for (auto key : {"frequency", "width", "intencity"}) {
                    const double value = Number(mouth[peak], key);
                    const double target = Number(nasal[peak], key);
                    if (value == target || value == 0) continue;
                    mouth[peak][key] = Blend(value, target, nasalMix);
                }
            }
        }
    }
    if (contrast[0] != 0 || contrast[1] != 0)
        ApplyVowelContrast(formants, baseline, contrast);

    double ratio = std::min(Semitones(2 * resonance), resonanceLimit_);
    if (ratio > 1) {
        for (auto key : formantBanks) {
            const auto* bank = ArrayMember(formants, key);
            if (!bank) continue;
            for (const auto& peak : *bank)
                ratio = std::min(ratio, std::max(1., frequencyLimit / Number(peak, "frequency")));
        }
    }
    for (std::size_t bankIndex = 0; bankIndex < std::size(formantBanks); ++bankIndex) {
        const auto key = formantBanks[bankIndex];
        auto bank = formants.find(key);
        if (bank == formants.end() || !bank->is_array()) continue;
        const auto& source = baseline.at(key);
        for (std::size_t i = 0; i < bank->size(); ++i) {
            auto& peak = (*bank)[i];
            if (ratio != 1) {
                peak["frequency"] = Number(peak, "frequency") * ratio;
                peak["width"] = Number(peak, "width") * ratio;
            }
            const double frequency = Number(source[i], "frequency");
            const double baseHeight = Number(peak, "intencity");
            const double brightnessWeight = frequency > 1500 ? std::min(std::log2(frequency / 1500) / 2, 1.) : 0;
            double height = baseHeight * (1 + 0.06 * brightness * brightnessWeight);
            // M01: add the two band contributions once, weighted by the original center.
            if (bankIndex < mouthCount && baseHeight > 0 && (core != 0 || sheen != 0)) {
                const double coreDelta = 0.035 * core * BandWeight(frequency, 3400, 0.65);
                const double sheenDelta = 0.025 * sheen * BandWeight(frequency, 8000, 0.40);
                height = std::max(0., height + coreDelta + sheenDelta);
            }
            if (std::isfinite(height) && height != baseHeight) peak["intencity"] = height;
        }
    }
}

void AbstractEditor::ApplySibilants(Json& adjusted) const
{
    const double common = 3 * Position(Sibilance);
    const double balance = 2 * Position(SibilanceBalance);
    if (common == 0 && balance == 0) return;

    auto& consonants = adjusted.at("consonants");
    for (std::size_t i = 0; i < std::size(sibilants); ++i) {
        const double decibels = common + (i == 0 ? balance : -balance);
        if (decibels == 0 || !Volumes(consonants, sibilants[i])) continue;
        const double gain = std::pow(10., decibels / 20);
        for (auto& point : consonants.at(sibilants[i]).at("volumes")) {
            const double value = Number(point, "value");
            if (value != 0) point["value"] = value * gain;
        }
    }
}

void AbstractEditor::Apply()
{
    Json adjusted = baseline_;
    ApplyVowels(adjusted);
    ApplySibilants(adjusted);
    const double breath = Position(Breath);
    if (breath != 0) {
        const double base = Number(baseline_, "fricative");
        adjusted["fricative"] = breath < 0 ? base * (1 + 0.7 * breath) : base + 0.35 * breath * (1 - base);
    }
    const auto* match = Member(baseline_, "matchVoiceF0");
    if (matchPitch_->IsThisEnabled() && matchPitch_->GetValue() != (match && *match == true))
        adjusted["matchVoiceF0"] = matchPitch_->GetValue();
    const double pitch = Position(Pitch);
    if (pitch != 0)
        adjusted["f0"] = Number(baseline_, "f0") * Semitones(4 * pitch);
    const double intonation = Position(Intonation);
    if (intonation != 0) {
        const double base = Number(baseline_, "intonationScale", 1.0);
        adjusted["intonationScale"] = intonation < 0 ? base * (1 + intonation) : base + 0.8 * intonation;
    }
    reset_->Enable(adjusted != baseline_);
    if (adjusted != data_) {
        data_ = std::move(adjusted);
        changed_();
    }
}
