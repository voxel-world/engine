export module vw.gfx:render.lit_pass;

import vulkan;

export namespace vw::gfx {

struct lit_pass_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout palette;
    vk::DescriptorSetLayout occupancy;
};

struct lit_pass_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet palette;
    vk::DescriptorSet occupancy;
};

}  // namespace vw::gfx
