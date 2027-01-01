// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - title patch tables, from Kiki machine_profile.c facts
// (machine_patch_profile_t: the guarded get_format BNE site, the factory config BL call sites
// returning valid, and any runtime word patches; runtime_patches_verified profiles only).
// Generated from the profiles; names and instruction words are theirs.

static const patch_site P_ac_dc_remastered_0_87_0[] = {
	{ 0x6c4cb0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x30f688ull, 0x9407a692u, 0x52800020u, "factory identity_init" },
	{ 0x37ccfcull, 0x9405f0f5u, 0x52800020u, "factory factory_status_cache" },
	{ 0x3a58d0ull, 0x94054e00u, 0x52800020u, "factory factory_license_gate" },
	{ 0x3a6220ull, 0x94054bacu, 0x52800020u, "factory factory_license_timeout_gate" },
	{ 0x53a954ull, 0x97fef9dfu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x605a14ull, 0x97fbcdafu, 0x52800020u, "factory ic_guided_setup_ui" },
};

static const patch_site P_fallout_le_0_80_0[] = {
	{ 0x7e9a40ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x4987b8ull, 0x9405a21au, 0x52800020u, "factory identity_init" },
	{ 0x49960cull, 0x94059e85u, 0x52800020u, "factory factory_status_cache" },
	{ 0x642874ull, 0x97fef9ebu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x6ed704ull, 0x97fc4e47u, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x733a90ull, 0x97fb3564u, 0x52800020u, "factory factory_license_gate" },
	{ 0x7343e0ull, 0x97fb3310u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_fallout_le_0_83_0[] = {
	{ 0xa4a300ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x71831cull, 0x94066341u, 0x52800020u, "factory config query" },
	{ 0x7e3ae8ull, 0x9403354eu, 0x52800020u, "factory config query" },
	{ 0x8462b0ull, 0x9401ab5cu, 0x52800020u, "factory config query" },
	{ 0x846c00ull, 0x9401a908u, 0x52800020u, "factory config query" },
	{ 0x89cab4ull, 0x9400515bu, 0x52800020u, "factory config query" },
	{ 0x96b614ull, 0x97fd1683u, 0x52800020u, "factory config query" },
};

static const patch_site P_fallout_pro_0_80_0[] = {
	{ 0x7c9d60ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x531f5cull, 0x9404d6edu, 0x52800020u, "factory factory_status_cache" },
	{ 0x5e0498ull, 0x94021d9eu, 0x52800020u, "factory factory_query_identity_candidate" },
	{ 0x604804ull, 0x94018cc3u, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x60efc0ull, 0x940162d4u, 0x52800020u, "factory factory_license_gate" },
	{ 0x60f910ull, 0x94016080u, 0x52800020u, "factory factory_license_timeout_gate" },
	{ 0x6458f4ull, 0x94008887u, 0x52800020u, "factory factory_key_status_ui" },
};

static const patch_site P_fallout_pro_0_81_0[] = {
	{ 0x9f8890ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x7cbc5cull, 0x9403dbddu, 0x52800020u, "factory factory_status_cache" },
	{ 0x75d8d8ull, 0x940594beu, 0x52800020u, "factory factory_query_identity_candidate" },
	{ 0x905bf4ull, 0x97fef3f7u, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x89b230ull, 0x94009e68u, 0x52800020u, "factory factory_license_gate" },
	{ 0x89bb80ull, 0x94009c14u, 0x52800020u, "factory factory_license_timeout_gate" },
	{ 0x78feb4ull, 0x9404cb47u, 0x52800020u, "factory factory_key_status_ui" },
};

static const patch_site P_pokemon_le_0_81_0[] = {
	{ 0x920cf0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x678358ull, 0x940720e6u, 0x52800020u, "factory identity_init" },
	{ 0x7b252cull, 0x94023871u, 0x52800020u, "factory factory_status_cache" },
	{ 0x7cbbd4ull, 0x9401d2c7u, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x84d284ull, 0x97ffcd1bu, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x86cb64ull, 0x97ff4ee3u, 0x52800020u, "factory factory_license_gate" },
	{ 0x86ce54ull, 0x97ff4e27u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_pokemon_le_0_82_0[] = {
	{ 0x945e50ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x7192e8ull, 0x94058ecau, 0x52800020u, "factory identity_init" },
	{ 0x68a50cull, 0x9407ca41u, 0x52800020u, "factory factory_status_cache" },
	{ 0x621a94ull, 0x94096cdfu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x8714b4ull, 0x94002e57u, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x711844ull, 0x9405ad73u, 0x52800020u, "factory factory_license_gate" },
	{ 0x711b34ull, 0x9405acb7u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_pokemon_le_0_84_0[] = {
	{ 0x976e40ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x77cd78ull, 0x94046afeu, 0x52800020u, "factory identity_init" },
	{ 0x615c6cull, 0x940a0741u, 0x52800020u, "factory factory_status_cache" },
	{ 0x5ec7c4ull, 0x940aac6bu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x89d034ull, 0x97ffea4fu, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x879060ull, 0x94007a44u, 0x52800020u, "factory factory_license_gate" },
	{ 0x8799b0ull, 0x940077f0u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_pokemon_le_0_85_0[] = {
	{ 0x97d6e0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x7eac58ull, 0x97fee246u, 0x52800020u, "factory identity_init" },
	{ 0x8523acull, 0x97fd4471u, 0x52800020u, "factory factory_status_cache" },
	{ 0x824d14ull, 0x97fdfa17u, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x6d3da4ull, 0x94033df3u, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x747800ull, 0x94016f5cu, 0x52800020u, "factory factory_license_gate" },
	{ 0x748150ull, 0x94016d08u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_pokemon_le_0_86_0[] = {
	{ 0x9ad480ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x69a968ull, 0x940601e6u, 0x52800020u, "factory identity_init" },
	{ 0x73044cull, 0x9403ab2du, 0x52800020u, "factory factory_status_cache" },
	{ 0x898a14ull, 0x97fe09bbu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x865304ull, 0x97fed77fu, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x740f80ull, 0x94036860u, 0x52800020u, "factory factory_license_gate" },
	{ 0x7418d0ull, 0x9403660cu, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_pokemon_le_0_87_0[] = {
	{ 0x9b6ec0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x7d1908ull, 0x940191e2u, 0x52800020u, "factory identity_init" },
	{ 0x82b81cull, 0x94002a1du, 0x52800020u, "factory factory_status_cache" },
	{ 0x7e26a4ull, 0x94014e7bu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x833a94ull, 0x9400097fu, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x8d8130ull, 0x97fd77d8u, 0x52800020u, "factory factory_license_gate" },
	{ 0x8d8a80ull, 0x97fd7584u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_pokemon_le_0_88_0[] = {
	{ 0x9b1af0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x641ba8ull, 0x94063802u, 0x52800020u, "factory identity_init" },
	{ 0x8a312cull, 0x97fcb2a1u, 0x52800020u, "factory factory_status_cache" },
	{ 0x60d9d4ull, 0x94070877u, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x8b9d84ull, 0x97fc578bu, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x771a60ull, 0x94017854u, 0x52800020u, "factory factory_license_gate" },
	{ 0x7723b0ull, 0x94017600u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_pokemon_pro_0_85_0[] = {
	{ 0x984680ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x70c634ull, 0x94069fe7u, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x7c3124ull, 0x9403c52bu, 0x52800020u, "factory ic_guided_setup_ui" },
	{ 0x819820ull, 0x94026b6cu, 0x52800020u, "factory factory_license_gate" },
	{ 0x81a170ull, 0x94026918u, 0x52800020u, "factory factory_license_timeout_gate" },
	{ 0x833188ull, 0x94020512u, 0x52800020u, "factory identity_init" },
	{ 0x85257cull, 0x94018815u, 0x52800020u, "factory factory_status_cache" },
};

static const patch_site P_star_wars_2025_le_0_85_0[] = {
	{ 0x5ca1a0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x2bbdacull, 0x9403fd99u, 0x52800020u, "factory factory_status_cache" },
	{ 0x46d4a4ull, 0x97fd37dbu, 0x52800020u, "factory identity_init" },
	{ 0x484f84ull, 0x97fcd923u, 0x52800020u, "factory factory_license_gate" },
	{ 0x485274ull, 0x97fcd867u, 0x52800020u, "factory factory_license_timeout_gate" },
	{ 0x49e304ull, 0x97fc7443u, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x4a4a94ull, 0x97fc5a5fu, 0x52800020u, "factory ic_guided_setup_ui" },
};

static const patch_site P_star_wars_2025_le_0_97_0[] = {
	{ 0x6db520ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x34efe4ull, 0x940454afu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x3c2adcull, 0x940285f1u, 0x52800020u, "factory factory_status_cache" },
	{ 0x476908ull, 0x97ffb666u, 0x52800020u, "factory identity_init" },
	{ 0x5cd700ull, 0x97fa5ae8u, 0x52800020u, "factory factory_license_gate" },
	{ 0x5ce050ull, 0x97fa5894u, 0x52800020u, "factory factory_license_timeout_gate" },
	{ 0x5f52d4ull, 0x97f9bbf3u, 0x52800020u, "factory ic_guided_setup_ui" },
};

static const patch_site P_walking_dead_remastered_le_0_91_0[] = {
	{ 0x601fd0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x26d13cull, 0x940a1775u, 0x52800020u, "factory factory_status_cache" },
	{ 0x361664ull, 0x9406462bu, 0x52800020u, "factory identity_or_registration" },
	{ 0x410494ull, 0x94038a9fu, 0x52800020u, "factory factory_license_gate" },
	{ 0x431d78ull, 0x94030466u, 0x52800020u, "factory identity_init" },
	{ 0x548484ull, 0x97feaaa3u, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x548774ull, 0x97fea9e7u, 0x52800020u, "factory factory_license_timeout_gate" },
};

static const patch_site P_walking_dead_remastered_le_0_93_0[] = {
	{ 0x624ae0ull, 0x54ffff81u, 0xd503201fu, "decoder_patch (get_format BNE)" },
	{ 0x3126c8ull, 0x9400291au, 0x52800020u, "factory identity_init" },
	{ 0x3e388cull, 0x97fce4a9u, 0x52800020u, "factory factory_status_cache" },
	{ 0x4be834ull, 0x97f978bfu, 0x52800020u, "factory factory_key_status_ui" },
	{ 0x567c60ull, 0x97f6d3b4u, 0x52800020u, "factory factory_license_gate" },
	{ 0x5685b0ull, 0x97f6d160u, 0x52800020u, "factory factory_license_timeout_gate" },
	{ 0x57e834ull, 0x97f678bfu, 0x52800020u, "factory ic_guided_setup_ui" },
};

static const patch_profile PATCH_PROFILES[] = {
	{ "ac_dc_remastered", "0.87.0", P_ac_dc_remastered_0_87_0, sizeof(P_ac_dc_remastered_0_87_0) / sizeof(P_ac_dc_remastered_0_87_0[0]) },
	{ "fallout_le", "0.80.0", P_fallout_le_0_80_0, sizeof(P_fallout_le_0_80_0) / sizeof(P_fallout_le_0_80_0[0]) },
	{ "fallout_le", "0.83.0", P_fallout_le_0_83_0, sizeof(P_fallout_le_0_83_0) / sizeof(P_fallout_le_0_83_0[0]) },
	{ "fallout_pro", "0.80.0", P_fallout_pro_0_80_0, sizeof(P_fallout_pro_0_80_0) / sizeof(P_fallout_pro_0_80_0[0]) },
	{ "fallout_pro", "0.81.0", P_fallout_pro_0_81_0, sizeof(P_fallout_pro_0_81_0) / sizeof(P_fallout_pro_0_81_0[0]) },
	{ "pokemon_le", "0.81.0", P_pokemon_le_0_81_0, sizeof(P_pokemon_le_0_81_0) / sizeof(P_pokemon_le_0_81_0[0]) },
	{ "pokemon_le", "0.82.0", P_pokemon_le_0_82_0, sizeof(P_pokemon_le_0_82_0) / sizeof(P_pokemon_le_0_82_0[0]) },
	{ "pokemon_le", "0.84.0", P_pokemon_le_0_84_0, sizeof(P_pokemon_le_0_84_0) / sizeof(P_pokemon_le_0_84_0[0]) },
	{ "pokemon_le", "0.85.0", P_pokemon_le_0_85_0, sizeof(P_pokemon_le_0_85_0) / sizeof(P_pokemon_le_0_85_0[0]) },
	{ "pokemon_le", "0.86.0", P_pokemon_le_0_86_0, sizeof(P_pokemon_le_0_86_0) / sizeof(P_pokemon_le_0_86_0[0]) },
	{ "pokemon_le", "0.87.0", P_pokemon_le_0_87_0, sizeof(P_pokemon_le_0_87_0) / sizeof(P_pokemon_le_0_87_0[0]) },
	{ "pokemon_le", "0.88.0", P_pokemon_le_0_88_0, sizeof(P_pokemon_le_0_88_0) / sizeof(P_pokemon_le_0_88_0[0]) },
	{ "pokemon_pro", "0.85.0", P_pokemon_pro_0_85_0, sizeof(P_pokemon_pro_0_85_0) / sizeof(P_pokemon_pro_0_85_0[0]) },
	{ "star_wars_2025_le", "0.85.0", P_star_wars_2025_le_0_85_0, sizeof(P_star_wars_2025_le_0_85_0) / sizeof(P_star_wars_2025_le_0_85_0[0]) },
	{ "star_wars_2025_le", "0.97.0", P_star_wars_2025_le_0_97_0, sizeof(P_star_wars_2025_le_0_97_0) / sizeof(P_star_wars_2025_le_0_97_0[0]) },
	{ "walking_dead_remastered_le", "0.91.0", P_walking_dead_remastered_le_0_91_0, sizeof(P_walking_dead_remastered_le_0_91_0) / sizeof(P_walking_dead_remastered_le_0_91_0[0]) },
	{ "walking_dead_remastered_le", "0.93.0", P_walking_dead_remastered_le_0_93_0, sizeof(P_walking_dead_remastered_le_0_93_0) / sizeof(P_walking_dead_remastered_le_0_93_0[0]) },
};
