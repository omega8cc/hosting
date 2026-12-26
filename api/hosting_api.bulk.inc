<?php
/**
 * @file
 * One task for many sites at once, as the panel's list of sites has it.
 *
 * The list asks no dialog and says nothing of a site it could not do; here each
 * one that is left out comes back with the reason. A run over some hundred sites
 * can take several calls: each says how far it came and what to send again.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.list');
module_load_include('inc', 'hosting_api', 'hosting_api.task');

/**
 * The most sites one call may name by their numbers.
 */
define('HOSTING_API_BULK_SITES', 100);

/**
 * How long one call goes on queuing, in seconds.
 */
define('HOSTING_API_BULK_SECONDS', 10);

/**
 * POST sites/tasks: queues a task for each of some sites, or for all a list has.
 */
function hosting_api_bulk_sites($request) {
  // What the panel's own list asks before it shows the actions.
  if (!user_access('administer sites')) {
    hosting_api_refuse('not_allowed');
  }
  $body = $request['body'];
  $types = array('backup', 'delete', 'disable', 'enable', 'verify');
  $wrong = array();
  $type = isset($body['type']) ? $body['type'] : NULL;
  if (!in_array($type, $types, TRUE)) {
    $wrong['type'] = 'This has to be one of these words: ' . implode(', ', $types) . '.';
  }
  $after = isset($body['next']) ? $body['next'] : '0';
  if (!is_string($after) || !preg_match('/^(?:0|[1-9][0-9]{0,9})$/D', $after)) {
    $wrong['next'] = 'This takes the value of "next" from the answer before.';
  }
  if (isset($body['sites']) === isset($body['all'])) {
    $wrong['sites'] = 'Name the sites here, or in "all" the filters of a list.';
  }
  elseif (isset($body['sites'])) {
    $sites = $body['sites'];
    if (!is_array($sites) || !$sites || array_values($sites) !== $sites || array_filter($sites, 'is_int') !== $sites) {
      $wrong['sites'] = 'This has to be a list of numbers.';
    }
    elseif (count($sites) > HOSTING_API_BULK_SITES) {
      $wrong['sites'] = 'At most ' . HOSTING_API_BULK_SITES . ' at once.';
    }
  }
  elseif (!is_array($body['all'])) {
    $wrong['all'] = 'This has to be an object with the filters of the list.';
  }
  elseif (!isset($body['expect']) || !is_int($body['expect'])) {
    $wrong['expect'] = 'This field is needed: how many sites the list had.';
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }

  if (isset($body['sites'])) {
    $nids = array_unique($sites);
    sort($nids);
    $many = count($nids);
  }
  else {
    $many = $body['expect'];
    $nids = hosting_api_bulk_listed($body['all'], $after === '0' ? $many : NULL);
  }
  hosting_api_bulk_check_confirm($type, $many, $body);

  $start = microtime(TRUE);
  $queued = 0;
  $left_out = array();
  $next = NULL;
  $nids = array_values(array_filter($nids, function ($nid) use ($after) {
    return $nid > (int) $after;
  }));
  foreach ($nids as $i => $nid) {
    if (microtime(TRUE) - $start > HOSTING_API_BULK_SECONDS) {
      $next = (string) $nids[$i - 1];
      break;
    }
    if ($i % 50 === 0) {
      // Loaded together, and not all that are left at once.
      entity_get_controller('node')->resetCache();
      node_load_multiple(array_slice($nids, $i, 50));
    }
    $site = $nid > 0 ? node_load($nid) : FALSE;
    $why = hosting_api_bulk_refusal($site, $type);
    if ($why === '') {
      $task = hosting_add_task($nid, $type);
      $said = hosting_api_form_warnings();
      if (is_object($task) && !empty($task->nid)) {
        $queued++;
        continue;
      }
      $why = $said ? implode(' ', $said) : 'The panel did not queue it.';
    }
    $left_out[] = array(
      'site' => $site && $site->type === 'site' && node_access('view', $site) ? hosting_api_reference($nid) : array('nid' => $nid, 'name' => NULL),
      'why' => $why,
    );
  }
  return array(
    'object' => 0,
    'task' => 0,
    'data' => array(
      'queued' => $queued,
      'left_out' => $left_out,
      // GET tasks with this, the type and by=me is the run.
      'since' => REQUEST_TIME,
      'next' => $next,
    ),
  );
}

/**
 * The numbers of the sites a list has under some filters, the lowest first.
 *
 * @param int|null $expect
 *   How many there have to be, or NULL further on: what this very run has
 *   queued can have changed the list already.
 */
function hosting_api_bulk_listed($filters, $expect) {
  $known = array('name', 'state', 'kind', 'client', 'platform', 'profile');
  $names = array();
  $sent = array();
  foreach ($filters as $name => $value) {
    if (!in_array((string) $name, $known, TRUE)) {
      $names['all.' . $name] = 1;
    }
    elseif (!is_string($value) && !is_int($value)) {
      hosting_api_refuse('invalid', '', array('all.' . $name => 'This takes one value, as in the list.'));
    }
    $sent[$name] = is_int($value) ? (string) $value : $value;
  }
  hosting_api_check_names($names, array());
  $query = hosting_api_sites_query($sent);
  $state = hosting_api_word($sent, 'state', array('attention', 'running', 'failed', 'disabled', 'newer'));
  if ($state !== NULL) {
    hosting_api_sites_in_state($query, $state);
  }
  $nids = array_map('intval', $query->fields('n', array('nid'))->orderBy('n.nid')->execute()->fetchCol());
  if ($expect !== NULL && count($nids) !== $expect) {
    hosting_api_refuse('changed', 'The list has changed since it was looked at.', array(), array('total' => count($nids)));
  }
  return $nids;
}

/**
 * Refuses to delete many sites until their number was typed.
 */
function hosting_api_bulk_check_confirm($type, $many, $body) {
  if ($type !== 'delete') {
    hosting_api_check_names(array_intersect_key($body, array('confirm' => 1)), array());
  }
  elseif (!isset($body['confirm']) || $body['confirm'] !== $many) {
    hosting_api_refuse('invalid', '', array('confirm' => 'Type how many sites are to be deleted, to confirm: ' . $many));
  }
}

/**
 * Why this task is not queued for this site now, or '' when it is.
 */
function hosting_api_bulk_refusal($site, $type) {
  if (!$site || $site->type !== 'site' || !node_access('view', $site)) {
    return 'There is no such site.';
  }
  if ($site->site_status == HOSTING_SITE_DELETED) {
    return 'The site is deleted.';
  }
  // Another change of the same site goes first. Let go at the request's end,
  // after everything is saved.
  if (!hosting_api_try_lock('hosting_api:object:' . $site->nid)) {
    return 'Something else is being changed about this site at the moment.';
  }
  $why = hosting_api_task_closed($site, $type);
  if ($why !== NULL) {
    return $why;
  }
  if (hosting_task_outstanding($site->nid, 'delete')) {
    return 'The site is being deleted.';
  }
  $done = array('enable' => HOSTING_SITE_ENABLED, 'disable' => HOSTING_SITE_DISABLED);
  if (isset($done[$type]) && $site->site_status == $done[$type]) {
    return $type === 'enable' ? 'The site is enabled already.' : 'The site is disabled already.';
  }
  return 'This task cannot be started for this site, or not by you.';
}
