export module vw.gfx:render.lit_pass;

import vulkan;

export namespace vw::gfx {

struct lit_pass_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout vacant;
    vk::DescriptorSetLayout lights;
    vk::DescriptorSetLayout palette;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout sky_light;
};

struct lit_pass_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet vacant;
    vk::DescriptorSet lights;
    vk::DescriptorSet palette;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet sky_light;
};

}  // namespace vw::gfx
