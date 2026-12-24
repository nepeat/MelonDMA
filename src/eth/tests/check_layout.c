/* Compares MlxEthLayout.h with Linux's mlx5_ifc.h, whose structures use one
 * byte per bit. Compiling is the test. */
#include "linux_shim.h"
#include "mlx5_ifc.h"
#include "MlxEthLayout.h"

#define X(name, layout, field, offset, width) \
    _Static_assert(offsetof(struct mlx5_ifc_##layout##_bits, field) == offset, #name " offset");
MLXETH_LAYOUT(X)
#undef X

/* Page and destination lists are flexible arrays: C has no size for them. */
_Static_assert(W_EQ_PAS == 64 && W_CQ_PAS == 64 && W_WQ_PAS == 64 && W_FTE_DEST == 64, "lists");

#define WIDTH(name, layout, field) \
    _Static_assert(sizeof(((struct mlx5_ifc_##layout##_bits *)0)->field) == W_##name, #name " width")
WIDTH(QUERY_ISSI_SUPPORTED, query_issi_out, supported_issi_dw0);
WIDTH(QUERY_ISSI_CURRENT, query_issi_out, current_issi);
WIDTH(SET_ISSI_CURRENT, set_issi_in, current_issi);
WIDTH(CAP_CMDIF_CHECKSUM, cmd_hca_cap, cmdif_checksum);
WIDTH(CAP_CACHE_LINE_128, cmd_hca_cap, cache_line_128byte);
WIDTH(CAP_UAR_4K, cmd_hca_cap, uar_4k);
WIDTH(CAP_LOG_UAR_PAGE_SZ, cmd_hca_cap, log_uar_page_sz);
WIDTH(CAP_SW_OWNER_ID, cmd_hca_cap, sw_owner_id);
WIDTH(ETH_CAP_CHECKSUM, per_protocol_networking_offload_caps, csum_cap);
WIDTH(ETH_CAP_LOG_MAX_LSO, per_protocol_networking_offload_caps, max_lso_cap);
WIDTH(INIT_HCA_SW_OWNER_ID, init_hca_in, sw_owner_id);
WIDTH(VPORT_MIN_INLINE, nic_vport_context, min_wqe_inline_mode);
WIDTH(VPORT_MTU, nic_vport_context, mtu);
WIDTH(VPORT_DISABLE_MC_LOOPBACK, nic_vport_context, disable_mc_local_lb);
WIDTH(VPORT_DISABLE_UC_LOOPBACK, nic_vport_context, disable_uc_local_lb);
WIDTH(MODIFY_VPORT_SELECT_UC_LOOPBACK, modify_nic_vport_context_in, field_select.disable_uc_local_lb);
WIDTH(MODIFY_VPORT_SELECT_MC_LOOPBACK, modify_nic_vport_context_in, field_select.disable_mc_local_lb);
WIDTH(VPORT_PROMISC_UC, nic_vport_context, promisc_uc);
WIDTH(VPORT_PROMISC_MC, nic_vport_context, promisc_mc);
WIDTH(VPORT_PROMISC_ALL, nic_vport_context, promisc_all);
WIDTH(VPORT_PERMANENT_ADDRESS, nic_vport_context, permanent_address);
WIDTH(QUERY_VPORT_CONTEXT, query_nic_vport_context_out, nic_vport_context);
WIDTH(QUERY_VPORT_STATE_ADMIN, query_vport_state_out, admin_state);
WIDTH(QUERY_VPORT_STATE_OPER, query_vport_state_out, state);
WIDTH(MODIFY_VPORT_STATE_ADMIN, modify_vport_state_in, admin_state);
WIDTH(MODIFY_VPORT_SELECT_PROMISC, modify_nic_vport_context_in, field_select.promisc);
WIDTH(MODIFY_VPORT_CONTEXT, modify_nic_vport_context_in, nic_vport_context);
WIDTH(ALLOC_UAR_INDEX, alloc_uar_out, uar);
WIDTH(ALLOC_PD_PD, alloc_pd_out, pd);
WIDTH(ALLOC_TD_TD, alloc_transport_domain_out, transport_domain);
WIDTH(EQ_LOG_SIZE, create_eq_in, eq_context_entry.log_eq_size);
WIDTH(EQ_UAR_PAGE, create_eq_in, eq_context_entry.uar_page);
WIDTH(EQ_INTR, create_eq_in, eq_context_entry.intr);
WIDTH(EQ_LOG_PAGE_SIZE, create_eq_in, eq_context_entry.log_page_size);
WIDTH(EQ_EVENT_BITMASK, create_eq_in, event_bitmask);
WIDTH(EQ_NUMBER, create_eq_out, eq_number);
WIDTH(CQ_LOG_SIZE, create_cq_in, cq_context.log_cq_size);
WIDTH(CQ_UAR_PAGE, create_cq_in, cq_context.uar_page);
WIDTH(CQ_PERIOD, create_cq_in, cq_context.cq_period);
WIDTH(CQ_MAX_COUNT, create_cq_in, cq_context.cq_max_count);
WIDTH(CQ_EQN, create_cq_in, cq_context.c_eqn_or_apu_element);
WIDTH(CQ_LOG_PAGE_SIZE, create_cq_in, cq_context.log_page_size);
WIDTH(CQ_DBR_ADDR, create_cq_in, cq_context.dbr_addr);
WIDTH(CQ_NUMBER, create_cq_out, cqn);
WIDTH(TIS_TRANSPORT_DOMAIN, create_tis_in, ctx.transport_domain);
WIDTH(TIS_NUMBER, create_tis_out, tisn);
WIDTH(SQ_FLUSH_IN_ERROR, create_sq_in, ctx.flush_in_error_en);
WIDTH(SQ_MIN_INLINE, create_sq_in, ctx.min_wqe_inline_mode);
WIDTH(SQ_TS_FORMAT, create_sq_in, ctx.ts_format);
WIDTH(SQ_STATE, create_sq_in, ctx.state);
WIDTH(SQ_CQN, create_sq_in, ctx.cqn);
WIDTH(SQ_TIS_LIST_SIZE, create_sq_in, ctx.tis_lst_sz);
WIDTH(SQ_TIS_0, create_sq_in, ctx.tis_num_0);
WIDTH(SQ_WQ, create_sq_in, ctx.wq);
WIDTH(SQ_NUMBER, create_sq_out, sqn);
WIDTH(MODIFY_SQ_FROM_STATE, modify_sq_in, sq_state);
WIDTH(MODIFY_SQ_NUMBER, modify_sq_in, sqn);
WIDTH(MODIFY_SQ_STATE, modify_sq_in, ctx.state);
WIDTH(RQ_VSD, create_rq_in, ctx.vsd);
WIDTH(RQ_MEM_TYPE, create_rq_in, ctx.mem_rq_type);
WIDTH(RQ_FLUSH_IN_ERROR, create_rq_in, ctx.flush_in_error_en);
WIDTH(RQ_TS_FORMAT, create_rq_in, ctx.ts_format);
WIDTH(RQ_STATE, create_rq_in, ctx.state);
WIDTH(RQ_CQN, create_rq_in, ctx.cqn);
WIDTH(RQ_WQ, create_rq_in, ctx.wq);
WIDTH(RQ_NUMBER, create_rq_out, rqn);
WIDTH(MODIFY_RQ_FROM_STATE, modify_rq_in, rq_state);
WIDTH(MODIFY_RQ_NUMBER, modify_rq_in, rqn);
WIDTH(MODIFY_RQ_STATE, modify_rq_in, ctx.state);
WIDTH(WQ_TYPE, wq, wq_type);
WIDTH(WQ_PD, wq, pd);
WIDTH(WQ_UAR_PAGE, wq, uar_page);
WIDTH(WQ_DBR_ADDR, wq, dbr_addr);
WIDTH(WQ_LOG_STRIDE, wq, log_wq_stride);
WIDTH(WQ_LOG_PAGE_SIZE, wq, log_wq_pg_sz);
WIDTH(WQ_LOG_SIZE, wq, log_wq_sz);
WIDTH(TIR_DISP_TYPE, create_tir_in, ctx.disp_type);
WIDTH(TIR_INLINE_RQN, create_tir_in, ctx.inline_rqn);
WIDTH(TIR_SELF_LB_BLOCK, create_tir_in, ctx.self_lb_block);
WIDTH(TIR_TRANSPORT_DOMAIN, create_tir_in, ctx.transport_domain);
WIDTH(TIR_NUMBER, create_tir_out, tirn);
WIDTH(FT_TYPE, create_flow_table_in, table_type);
WIDTH(FT_LEVEL, create_flow_table_in, flow_table_context.level);
WIDTH(FT_LOG_SIZE, create_flow_table_in, flow_table_context.log_size);
WIDTH(FT_ID, create_flow_table_out, table_id);
WIDTH(FG_TYPE, create_flow_group_in, table_type);
WIDTH(FG_TABLE_ID, create_flow_group_in, table_id);
WIDTH(FG_START, create_flow_group_in, start_flow_index);
WIDTH(FG_END, create_flow_group_in, end_flow_index);
WIDTH(FG_MATCH_ENABLE, create_flow_group_in, match_criteria_enable);
WIDTH(FG_ID, create_flow_group_out, group_id);
WIDTH(FTE_TYPE, set_fte_in, table_type);
WIDTH(FTE_TABLE_ID, set_fte_in, table_id);
WIDTH(FTE_INDEX, set_fte_in, flow_index);
WIDTH(FTE_GROUP_ID, set_fte_in, flow_context.group_id);
WIDTH(FTE_ACTION, set_fte_in, flow_context.action);
WIDTH(FTE_DEST_COUNT, set_fte_in, flow_context.destination_list_size);
WIDTH(DEST_TYPE, dest_format_struct, destination_type);
WIDTH(DEST_ID, dest_format_struct, destination_id);
WIDTH(FT_ROOT_TYPE, set_flow_table_root_in, table_type);
WIDTH(FT_ROOT_TABLE_ID, set_flow_table_root_in, table_id);
WIDTH(DESTROY_FT_TYPE, destroy_flow_table_in, table_type);
WIDTH(DESTROY_FT_TABLE_ID, destroy_flow_table_in, table_id);
WIDTH(DESTROY_FG_TYPE, destroy_flow_group_in, table_type);
WIDTH(DESTROY_FG_TABLE_ID, destroy_flow_group_in, table_id);
WIDTH(DESTROY_FG_GROUP_ID, destroy_flow_group_in, group_id);
WIDTH(DELETE_FTE_TYPE, delete_fte_in, table_type);
WIDTH(DELETE_FTE_TABLE_ID, delete_fte_in, table_id);
WIDTH(DELETE_FTE_INDEX, delete_fte_in, flow_index);
WIDTH(DESTROY_EQ_NUMBER, destroy_eq_in, eq_number);
WIDTH(DESTROY_OBJECT_ID, destroy_sq_in, sqn);
WIDTH(MKEY_ACCESS_MODE, create_mkey_in, memory_key_mkey_entry.access_mode_1_0);
WIDTH(MKEY_LOCAL_WRITE, create_mkey_in, memory_key_mkey_entry.lw);
WIDTH(MKEY_LOCAL_READ, create_mkey_in, memory_key_mkey_entry.lr);
WIDTH(MKEY_QPN, create_mkey_in, memory_key_mkey_entry.qpn);
WIDTH(MKEY_LENGTH64, create_mkey_in, memory_key_mkey_entry.length64);
WIDTH(MKEY_PD, create_mkey_in, memory_key_mkey_entry.pd);
WIDTH(MKEY_INDEX, create_mkey_out, mkey_index);
WIDTH(COUNTER_RX_ERRORS, query_vport_counter_out, received_errors.packets);
WIDTH(COUNTER_TX_ERRORS, query_vport_counter_out, transmit_errors.packets);
WIDTH(COUNTER_RX_BROADCAST, query_vport_counter_out, received_eth_broadcast.packets);
WIDTH(COUNTER_TX_BROADCAST, query_vport_counter_out, transmitted_eth_broadcast.packets);
WIDTH(COUNTER_RX_UNICAST, query_vport_counter_out, received_eth_unicast.packets);
WIDTH(COUNTER_TX_UNICAST, query_vport_counter_out, transmitted_eth_unicast.packets);
WIDTH(COUNTER_RX_MULTICAST, query_vport_counter_out, received_eth_multicast.packets);
WIDTH(COUNTER_TX_MULTICAST, query_vport_counter_out, transmitted_eth_multicast.packets);

#define X(layout, bytes) \
    _Static_assert(sizeof(struct mlx5_ifc_##layout##_bits) == 8 * (bytes), #layout " size");
MLXETH_SIZES(X)
#undef X
