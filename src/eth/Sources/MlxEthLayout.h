/*
 * MlxEthLayout.h: firmware command fields this driver uses.
 *
 * Each row is name, mlx5_ifc structure, field, bit offset, bit width. Offsets
 * count from the most significant bit of byte zero. tests/check_layout.c
 * compares every row with Linux's mlx5_ifc.h, so a row is never taken on trust.
 */
#ifndef MLXETH_LAYOUT_H
#define MLXETH_LAYOUT_H

#include <stdint.h>

#define MLXETH_LAYOUT(X) \
    X(QUERY_ISSI_SUPPORTED, query_issi_out, supported_issi_dw0, 0x360, 32) \
    X(QUERY_ISSI_CURRENT, query_issi_out, current_issi, 0x50, 16) \
    X(SET_ISSI_CURRENT, set_issi_in, current_issi, 0x50, 16) \
    X(CAP_CMDIF_CHECKSUM, cmd_hca_cap, cmdif_checksum, 0x210, 2) \
    X(CAP_CACHE_LINE_128, cmd_hca_cap, cache_line_128byte, 0x164, 1) \
    X(CAP_UAR_4K, cmd_hca_cap, uar_4k, 0x240, 1) \
    X(CAP_LOG_UAR_PAGE_SZ, cmd_hca_cap, log_uar_page_sz, 0x490, 16) \
    X(CAP_SW_OWNER_ID, cmd_hca_cap, sw_owner_id, 0x61e, 1) \
    X(ETH_CAP_CHECKSUM, per_protocol_networking_offload_caps, csum_cap, 0x0, 1) \
    X(ETH_CAP_LOG_MAX_LSO, per_protocol_networking_offload_caps, max_lso_cap, 0xb, 5) \
    X(INIT_HCA_SW_OWNER_ID, init_hca_in, sw_owner_id, 0x80, 128) \
    X(VPORT_MIN_INLINE, nic_vport_context, min_wqe_inline_mode, 0x5, 3) \
    X(VPORT_MTU, nic_vport_context, mtu, 0x130, 16) \
    X(VPORT_DISABLE_MC_LOOPBACK, nic_vport_context, disable_mc_local_lb, 0x1d, 1) \
    X(VPORT_DISABLE_UC_LOOPBACK, nic_vport_context, disable_uc_local_lb, 0x1e, 1) \
    X(MODIFY_VPORT_SELECT_UC_LOOPBACK, modify_nic_vport_context_in, field_select.disable_uc_local_lb, 0x74, 1) \
    X(MODIFY_VPORT_SELECT_MC_LOOPBACK, modify_nic_vport_context_in, field_select.disable_mc_local_lb, 0x75, 1) \
    X(VPORT_PROMISC_UC, nic_vport_context, promisc_uc, 0x780, 1) \
    X(VPORT_PROMISC_MC, nic_vport_context, promisc_mc, 0x781, 1) \
    X(VPORT_PROMISC_ALL, nic_vport_context, promisc_all, 0x782, 1) \
    X(VPORT_PERMANENT_ADDRESS, nic_vport_context, permanent_address, 0x7a0, 64) \
    X(QUERY_VPORT_CONTEXT, query_nic_vport_context_out, nic_vport_context, 0x80, 2048) \
    X(QUERY_VPORT_STATE_ADMIN, query_vport_state_out, admin_state, 0x78, 4) \
    X(QUERY_VPORT_STATE_OPER, query_vport_state_out, state, 0x7c, 4) \
    X(MODIFY_VPORT_STATE_ADMIN, modify_vport_state_in, admin_state, 0x78, 4) \
    X(MODIFY_VPORT_SELECT_PROMISC, modify_nic_vport_context_in, field_select.promisc, 0x7b, 1) \
    X(MODIFY_VPORT_CONTEXT, modify_nic_vport_context_in, nic_vport_context, 0x800, 2048) \
    X(ALLOC_UAR_INDEX, alloc_uar_out, uar, 0x48, 24) \
    X(ALLOC_PD_PD, alloc_pd_out, pd, 0x48, 24) \
    X(ALLOC_TD_TD, alloc_transport_domain_out, transport_domain, 0x48, 24) \
    X(EQ_LOG_SIZE, create_eq_in, eq_context_entry.log_eq_size, 0xe3, 5) \
    X(EQ_UAR_PAGE, create_eq_in, eq_context_entry.uar_page, 0xe8, 24) \
    X(EQ_INTR, create_eq_in, eq_context_entry.intr, 0x134, 12) \
    X(EQ_LOG_PAGE_SIZE, create_eq_in, eq_context_entry.log_page_size, 0x143, 5) \
    X(EQ_EVENT_BITMASK, create_eq_in, event_bitmask, 0x2c0, 256) \
    X(EQ_PAS, create_eq_in, pas, 0x880, 64) \
    X(EQ_NUMBER, create_eq_out, eq_number, 0x58, 8) \
    X(CQ_LOG_SIZE, create_cq_in, cq_context.log_cq_size, 0xe3, 5) \
    X(CQ_UAR_PAGE, create_cq_in, cq_context.uar_page, 0xe8, 24) \
    X(CQ_PERIOD, create_cq_in, cq_context.cq_period, 0x104, 12) \
    X(CQ_MAX_COUNT, create_cq_in, cq_context.cq_max_count, 0x110, 16) \
    X(CQ_EQN, create_cq_in, cq_context.c_eqn_or_apu_element, 0x120, 32) \
    X(CQ_LOG_PAGE_SIZE, create_cq_in, cq_context.log_page_size, 0x143, 5) \
    X(CQ_DBR_ADDR, create_cq_in, cq_context.dbr_addr, 0x240, 64) \
    X(CQ_PAS, create_cq_in, pas, 0x880, 64) \
    X(CQ_NUMBER, create_cq_out, cqn, 0x48, 24) \
    X(TIS_TRANSPORT_DOMAIN, create_tis_in, ctx.transport_domain, 0x228, 24) \
    X(TIS_NUMBER, create_tis_out, tisn, 0x48, 24) \
    X(SQ_FLUSH_IN_ERROR, create_sq_in, ctx.flush_in_error_en, 0x103, 1) \
    X(SQ_MIN_INLINE, create_sq_in, ctx.min_wqe_inline_mode, 0x105, 3) \
    X(SQ_TS_FORMAT, create_sq_in, ctx.ts_format, 0x11a, 2) \
    X(SQ_STATE, create_sq_in, ctx.state, 0x108, 4) \
    X(SQ_CQN, create_sq_in, ctx.cqn, 0x148, 24) \
    X(SQ_TIS_LIST_SIZE, create_sq_in, ctx.tis_lst_sz, 0x200, 16) \
    X(SQ_TIS_0, create_sq_in, ctx.tis_num_0, 0x268, 24) \
    X(SQ_WQ, create_sq_in, ctx.wq, 0x280, 1536) \
    X(SQ_NUMBER, create_sq_out, sqn, 0x48, 24) \
    X(MODIFY_SQ_FROM_STATE, modify_sq_in, sq_state, 0x40, 4) \
    X(MODIFY_SQ_NUMBER, modify_sq_in, sqn, 0x48, 24) \
    X(MODIFY_SQ_STATE, modify_sq_in, ctx.state, 0x108, 4) \
    X(RQ_VSD, create_rq_in, ctx.vsd, 0x103, 1) \
    X(RQ_MEM_TYPE, create_rq_in, ctx.mem_rq_type, 0x104, 4) \
    X(RQ_FLUSH_IN_ERROR, create_rq_in, ctx.flush_in_error_en, 0x10d, 1) \
    X(RQ_TS_FORMAT, create_rq_in, ctx.ts_format, 0x11a, 2) \
    X(RQ_STATE, create_rq_in, ctx.state, 0x108, 4) \
    X(RQ_CQN, create_rq_in, ctx.cqn, 0x148, 24) \
    X(RQ_WQ, create_rq_in, ctx.wq, 0x280, 1536) \
    X(RQ_NUMBER, create_rq_out, rqn, 0x48, 24) \
    X(MODIFY_RQ_FROM_STATE, modify_rq_in, rq_state, 0x40, 4) \
    X(MODIFY_RQ_NUMBER, modify_rq_in, rqn, 0x48, 24) \
    X(MODIFY_RQ_STATE, modify_rq_in, ctx.state, 0x108, 4) \
    X(WQ_TYPE, wq, wq_type, 0x0, 4) \
    X(WQ_PD, wq, pd, 0x48, 24) \
    X(WQ_UAR_PAGE, wq, uar_page, 0x68, 24) \
    X(WQ_DBR_ADDR, wq, dbr_addr, 0x80, 64) \
    X(WQ_LOG_STRIDE, wq, log_wq_stride, 0x10c, 4) \
    X(WQ_LOG_PAGE_SIZE, wq, log_wq_pg_sz, 0x113, 5) \
    X(WQ_LOG_SIZE, wq, log_wq_sz, 0x11b, 5) \
    X(WQ_PAS, wq, pas, 0x600, 64) \
    X(TIR_DISP_TYPE, create_tir_in, ctx.disp_type, 0x120, 4) \
    X(TIR_INLINE_RQN, create_tir_in, ctx.inline_rqn, 0x1e8, 24) \
    X(TIR_SELF_LB_BLOCK, create_tir_in, ctx.self_lb_block, 0x226, 2) \
    X(TIR_TRANSPORT_DOMAIN, create_tir_in, ctx.transport_domain, 0x228, 24) \
    X(TIR_NUMBER, create_tir_out, tirn, 0x48, 24) \
    X(FT_TYPE, create_flow_table_in, table_type, 0x80, 8) \
    X(FT_LEVEL, create_flow_table_in, flow_table_context.level, 0xc8, 8) \
    X(FT_LOG_SIZE, create_flow_table_in, flow_table_context.log_size, 0xd8, 8) \
    X(FT_ID, create_flow_table_out, table_id, 0x48, 24) \
    X(FG_TYPE, create_flow_group_in, table_type, 0x80, 8) \
    X(FG_TABLE_ID, create_flow_group_in, table_id, 0xa8, 24) \
    X(FG_START, create_flow_group_in, start_flow_index, 0xe0, 32) \
    X(FG_END, create_flow_group_in, end_flow_index, 0x120, 32) \
    X(FG_MATCH_ENABLE, create_flow_group_in, match_criteria_enable, 0x1f8, 8) \
    X(FG_ID, create_flow_group_out, group_id, 0x48, 24) \
    X(FTE_TYPE, set_fte_in, table_type, 0x80, 8) \
    X(FTE_TABLE_ID, set_fte_in, table_id, 0xa8, 24) \
    X(FTE_INDEX, set_fte_in, flow_index, 0x100, 32) \
    X(FTE_GROUP_ID, set_fte_in, flow_context.group_id, 0x220, 32) \
    X(FTE_ACTION, set_fte_in, flow_context.action, 0x270, 16) \
    X(FTE_DEST_COUNT, set_fte_in, flow_context.destination_list_size, 0x288, 24) \
    X(FTE_DEST, set_fte_in, flow_context.destination, 0x1a00, 64) \
    X(DEST_TYPE, dest_format_struct, destination_type, 0x0, 8) \
    X(DEST_ID, dest_format_struct, destination_id, 0x8, 24) \
    X(FT_ROOT_TYPE, set_flow_table_root_in, table_type, 0x80, 8) \
    X(FT_ROOT_TABLE_ID, set_flow_table_root_in, table_id, 0xa8, 24) \
    X(DESTROY_FT_TYPE, destroy_flow_table_in, table_type, 0x80, 8) \
    X(DESTROY_FT_TABLE_ID, destroy_flow_table_in, table_id, 0xa8, 24) \
    X(DESTROY_FG_TYPE, destroy_flow_group_in, table_type, 0x80, 8) \
    X(DESTROY_FG_TABLE_ID, destroy_flow_group_in, table_id, 0xa8, 24) \
    X(DESTROY_FG_GROUP_ID, destroy_flow_group_in, group_id, 0xc0, 32) \
    X(DELETE_FTE_TYPE, delete_fte_in, table_type, 0x80, 8) \
    X(DELETE_FTE_TABLE_ID, delete_fte_in, table_id, 0xa8, 24) \
    X(DELETE_FTE_INDEX, delete_fte_in, flow_index, 0x100, 32) \
    X(DESTROY_EQ_NUMBER, destroy_eq_in, eq_number, 0x58, 8) \
    X(DESTROY_OBJECT_ID, destroy_sq_in, sqn, 0x48, 24) \
    X(MKEY_ACCESS_MODE, create_mkey_in, memory_key_mkey_entry.access_mode_1_0, 0x96, 2) \
    X(MKEY_LOCAL_WRITE, create_mkey_in, memory_key_mkey_entry.lw, 0x94, 1) \
    X(MKEY_LOCAL_READ, create_mkey_in, memory_key_mkey_entry.lr, 0x95, 1) \
    X(MKEY_QPN, create_mkey_in, memory_key_mkey_entry.qpn, 0xa0, 24) \
    X(MKEY_LENGTH64, create_mkey_in, memory_key_mkey_entry.length64, 0xe0, 1) \
    X(MKEY_PD, create_mkey_in, memory_key_mkey_entry.pd, 0xe8, 24) \
    X(MKEY_INDEX, create_mkey_out, mkey_index, 0x48, 24) \
    X(COUNTER_RX_ERRORS, query_vport_counter_out, received_errors.packets, 0x80, 64) \
    X(COUNTER_TX_ERRORS, query_vport_counter_out, transmit_errors.packets, 0x100, 64) \
    X(COUNTER_RX_BROADCAST, query_vport_counter_out, received_eth_broadcast.packets, 0x380, 64) \
    X(COUNTER_TX_BROADCAST, query_vport_counter_out, transmitted_eth_broadcast.packets, 0x400, 64) \
    X(COUNTER_RX_UNICAST, query_vport_counter_out, received_eth_unicast.packets, 0x480, 64) \
    X(COUNTER_TX_UNICAST, query_vport_counter_out, transmitted_eth_unicast.packets, 0x500, 64) \
    X(COUNTER_RX_MULTICAST, query_vport_counter_out, received_eth_multicast.packets, 0x580, 64) \
    X(COUNTER_TX_MULTICAST, query_vport_counter_out, transmitted_eth_multicast.packets, 0x600, 64)

/* Structure sizes in bytes, without any trailing page list. */
#define MLXETH_SIZES(X) \
    X(create_eq_in, 272) \
    X(create_cq_in, 272) \
    X(create_tis_in, 192) \
    X(create_tis_out, 16) \
    X(create_sq_in, 272) \
    X(create_sq_out, 16) \
    X(modify_sq_in, 272) \
    X(create_rq_in, 272) \
    X(modify_rq_in, 272) \
    X(create_tir_in, 272) \
    X(create_flow_table_in, 64) \
    X(create_flow_group_in, 1024) \
    X(set_fte_in, 832) \
    X(dest_format_struct, 8) \
    X(set_flow_table_root_in, 64) \
    X(destroy_flow_table_in, 64) \
    X(destroy_flow_group_in, 64) \
    X(delete_fte_in, 64) \
    X(modify_nic_vport_context_in, 512) \
    X(query_nic_vport_context_out, 272) \
    X(modify_vport_state_in, 16) \
    X(query_vport_state_out, 16) \
    X(query_vport_counter_out, 528) \
    X(wq, 192) \
    X(create_mkey_in, 272) \
    X(query_vport_counter_in, 32)

enum {
#define X(name, layout, field, offset, width) L_##name = offset, W_##name = width,
    MLXETH_LAYOUT(X)
#undef X
#define X(layout, bytes) S_##layout = bytes,
    MLXETH_SIZES(X)
#undef X
};

#define ETH_SET(buffer, name, value) mlxSetBits(buffer, L_##name, W_##name, value)
#define ETH_GET(buffer, name) mlxGetBits(buffer, L_##name, W_##name)

#endif
