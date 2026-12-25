// SPDX-License-Identifier: GPL-3.0-or-later
// Hallway Engine by LoreanXavier, modified for XStation UWP.
    const auto used=xs_memory_mib();
    const int fps=xs_fps();
    std::string label="Memory: ";
    label+=used?std::to_string(used)+" MiB":"--";
    label+="  |  FPS: ";
    label+=fps>=0?std::to_string(fps):"--";
    ui::TextLayout layout=ui::LayoutText(label,style,0.0f);
    const glm::vec2 origin{16.0f,12.0f};
    const glm::vec2 end=origin+glm::vec2(layout.width+2.0f,layout.height);
    ui::PlaceText(layout,origin,end,ui::TextAlign::Start,ui::TextAlign::Start,ui::TextAlign::Start);
    DrawText(batch,canvas,*font,layout,glm::vec4(1.0f),ui::UiBlend::Alpha,ui::UiShade::Border);
}
